// Track 6 tests: Linux systems programming. The event loop and the fd
// helpers, systemd's protocols, the mmap'ed book, dlopen plugins, fork/exec
// with pidfds, /proc, the server in-process (edge- and level-triggered), and
// the real chess_analyzerd binary end to end. Linux only.

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <gtest/gtest.h>

#include "core/position.hpp"
#include "daemon/event_loop.hpp"
#include "daemon/opening_book.hpp"
#include "daemon/plugin_engine.hpp"
#include "daemon/plugin_host.hpp"
#include "daemon/proc.hpp"
#include "daemon/protocol.hpp"
#include "daemon/server.hpp"
#include "daemon/subprocess.hpp"
#include "daemon/systemd.hpp"

using namespace chess;
using namespace chess::daemon;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

namespace {

constexpr const char* AfterE4 = "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1";
const std::string Start(StartFen);

// A fresh directory under /tmp, removed afterwards. (Unix socket paths must
// be short: at most 107 bytes.)
class TempDir {
public:
    TempDir() {
        char tmpl[] = "/tmp/chesscpp-XXXXXX";
        if (!mkdtemp(tmpl)) throw std::runtime_error("mkdtemp failed");
        path_ = tmpl;
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path_, ec);
    }
    const fs::path& path() const { return path_; }
    std::string operator/(const std::string& name) const { return (path_ / name).string(); }

private:
    fs::path path_;
};

UniqueFd connect_unix(const std::string& path) {
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.data(), std::min(path.size(), sizeof(addr.sun_path) - 1));
    UniqueFd fd(socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0));
    if (connect(fd.get(), reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) return {};
    timeval tv{10, 0};  // a hung server fails the test instead of hanging it
    setsockopt(fd.get(), SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    return fd;
}

UniqueFd listen_unix(const std::string& path) {
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.data(), path.size());
    UniqueFd fd(socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0));
    if (bind(fd.get(), reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0 || listen(fd.get(), 16) != 0) return {};
    return fd;
}

// A client connection speaking the line protocol.
class Conn {
public:
    explicit Conn(const std::string& path) : fd_(connect_unix(path)) {}
    bool ok() const { return static_cast<bool>(fd_); }
    int fd() const { return fd_.get(); }
    void send(std::string_view data) {
        while (!data.empty()) {
            const ssize_t n = ::send(fd_.get(), data.data(), data.size(), MSG_NOSIGNAL);
            if (n <= 0) return;
            data.remove_prefix(static_cast<std::size_t>(n));
        }
    }
    // The next line, or "<eof>" / "<error>".
    std::string line() {
        for (;;) {
            if (const auto nl = buffer_.find('\n'); nl != std::string::npos) {
                std::string l = buffer_.substr(0, nl);
                buffer_.erase(0, nl + 1);
                return l;
            }
            char chunk[4096];
            const ssize_t n = ::read(fd_.get(), chunk, sizeof(chunk));
            if (n == 0) return "<eof>";
            if (n < 0) return "<error>";
            buffer_.append(chunk, static_cast<std::size_t>(n));
        }
    }
    std::string ask(const std::string& request) {
        send(request + "\n");
        return line();
    }

private:
    UniqueFd fd_;
    std::string buffer_;
};

bool wait_for_socket(const std::string& path, std::chrono::milliseconds timeout = 10s) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (Conn(path).ok()) return true;
        std::this_thread::sleep_for(20ms);
    }
    return false;
}

template <typename Pred>
bool eventually(Pred pred, std::chrono::milliseconds timeout = 10s) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) return true;
        std::this_thread::sleep_for(20ms);
    }
    return pred();
}

std::optional<fs::path> stockfish_path() {
    const char* p = std::getenv("CHESSCPP_STOCKFISH");
    if (!p || !*p || !fs::exists(p)) return std::nullopt;
    return fs::path(p);
}

}  // namespace

// ---------------------------------------------------------------------------
// Protocol

TEST(Protocol, LineBufferReassemblesLinesAcrossReads) {
    LineBuffer b;
    b.append("pi");
    EXPECT_FALSE(b.next_line());
    b.append("ng\r\nstats\nbo");
    EXPECT_EQ(b.next_line(), "ping");  // "\r" stripped too
    EXPECT_EQ(b.next_line(), "stats");
    EXPECT_FALSE(b.next_line());
    b.append("ok x\n");
    EXPECT_EQ(b.next_line(), "book x");
}

TEST(Protocol, LineBufferDetectsAnOverlongLine) {
    LineBuffer b(10);
    b.append("short\n");
    EXPECT_FALSE(b.overflowed());
    b.append(std::string(11, 'x'));
    EXPECT_TRUE(b.overflowed());
}

TEST(Protocol, ParsesRequests) {
    EXPECT_TRUE(std::holds_alternative<PingRequest>(*parse_request("ping")));
    EXPECT_TRUE(std::holds_alternative<StatsRequest>(*parse_request("  stats  ")));
    const auto a = parse_request("analyze movetime=250 multipv=3 " + Start);
    ASSERT_TRUE(a);
    const auto& req = std::get<AnalyzeRequest>(*a);
    EXPECT_EQ(req.fen, Start);
    EXPECT_EQ(req.movetime, 250ms);
    EXPECT_EQ(req.multipv, 3);
    const auto plain = std::get<AnalyzeRequest>(*parse_request("analyze " + Start));
    EXPECT_FALSE(plain.movetime);
    const auto ann = std::get<AnnotateRequest>(*parse_request("annotate e2e4 " + Start));
    EXPECT_EQ(ann.move, "e2e4");
    EXPECT_EQ(ann.fen, Start);
}

TEST(Protocol, RejectsBadRequests) {
    EXPECT_FALSE(parse_request(""));
    EXPECT_FALSE(parse_request("fly"));
    EXPECT_FALSE(parse_request("book"));
    EXPECT_FALSE(parse_request("analyze"));
    EXPECT_FALSE(parse_request("analyze depth=3 " + Start));
    EXPECT_FALSE(parse_request("analyze movetime=-5 " + Start));
    EXPECT_FALSE(parse_request("analyze multipv=50 " + Start));
}

// ---------------------------------------------------------------------------
// The event loop and the fd helpers

TEST(EventLoop, EventfdWakesTheLoopFromAnotherThread) {
    EventLoop loop;
    UniqueFd ev = make_eventfd();
    std::uint64_t got = 0;
    loop.add(ev.get(), EPOLLIN, [&](std::uint32_t) { got = drain_eventfd(ev.get()); });
    std::jthread other([&] {
        signal_eventfd(ev.get());
        signal_eventfd(ev.get());
    });
    other.join();
    EXPECT_EQ(loop.run_once(5s), 1);
    EXPECT_EQ(got, 2u);  // the counter adds up: two wakeups, one event
    EXPECT_EQ(loop.run_once(0ms), 0);
}

TEST(EventLoop, LevelTriggeredRepeatsEdgeTriggeredDoesNot) {
    for (const bool edge : {false, true}) {
        SCOPED_TRACE(edge ? "edge-triggered" : "level-triggered");
        int p[2];
        ASSERT_EQ(pipe2(p, O_CLOEXEC | O_NONBLOCK), 0);
        UniqueFd r(p[0]), w(p[1]);
        EventLoop loop;
        int calls = 0;
        loop.add(r.get(), EPOLLIN | (edge ? EPOLLET : 0u), [&](std::uint32_t) {
            char c;
            ASSERT_EQ(::read(r.get(), &c, 1), 1);  // read only ONE of the two bytes
            ++calls;
        });
        ASSERT_EQ(::write(w.get(), "ab", 2), 2);
        EXPECT_EQ(loop.run_once(1s), 1);
        // One byte is still unread. Level: reported again. Edge: silence,
        // until new data arrives (the bug edge-triggered code must avoid).
        EXPECT_EQ(loop.run_once(50ms), edge ? 0 : 1);
        if (edge) {
            ASSERT_EQ(::write(w.get(), "c", 1), 1);
            EXPECT_EQ(loop.run_once(1s), 1);
        }
        EXPECT_EQ(calls, 2);
    }
}

TEST(EventLoop, AHandlerMayRemoveItselfAndOthers) {
    EventLoop loop;
    UniqueFd a = make_eventfd(), b = make_eventfd();
    int calls = 0;
    loop.add(a.get(), EPOLLIN, [&](std::uint32_t) {
        ++calls;
        loop.remove(a.get());
        loop.remove(b.get());
    });
    loop.add(b.get(), EPOLLIN, [&](std::uint32_t) {
        ++calls;
        loop.remove(a.get());
        loop.remove(b.get());
    });
    signal_eventfd(a.get());
    signal_eventfd(b.get());
    EXPECT_EQ(loop.run_once(1s), 1);  // the second event was for a removed fd: skipped
    EXPECT_EQ(calls, 1);
}

TEST(EventLoop, TimerfdFires) {
    EventLoop loop;
    UniqueFd t = make_timerfd();
    std::uint64_t expirations = 0;
    loop.add(t.get(), EPOLLIN, [&](std::uint32_t) { expirations = read_timer(t.get()); });
    const auto t0 = std::chrono::steady_clock::now();
    arm_timer(t.get(), 30ms);
    EXPECT_EQ(loop.run_once(2s), 1);
    EXPECT_GE(std::chrono::steady_clock::now() - t0, 25ms);
    EXPECT_EQ(expirations, 1u);
}

TEST(EventLoop, SignalfdTurnsASignalIntoAReadableFd) {
    UniqueFd sfd = make_signalfd({SIGUSR1});
    EventLoop loop;
    std::optional<int> got;
    loop.add(sfd.get(), EPOLLIN, [&](std::uint32_t) { got = read_signal(sfd.get()); });
    ASSERT_EQ(raise(SIGUSR1), 0);  // blocked: it stays pending instead of killing us
    EXPECT_EQ(loop.run_once(2s), 1);
    EXPECT_EQ(got, SIGUSR1);
    EXPECT_FALSE(read_signal(sfd.get()));  // consumed
}

// ---------------------------------------------------------------------------
// systemd protocols

TEST(Systemd, ParsesListenFds) {
    EXPECT_EQ(parse_listen_fds(nullptr, nullptr, 100), 0);
    EXPECT_EQ(parse_listen_fds("100", "2", 100), 2);
    EXPECT_EQ(parse_listen_fds("99", "2", 100), 0);  // meant for another process
    EXPECT_FALSE(parse_listen_fds("abc", "1", 100));
    EXPECT_FALSE(parse_listen_fds("100", "x", 100));
}

TEST(Systemd, NotifySendsADatagramToNotifySocket) {
    TempDir dir;
    const std::string path = dir / "notify";
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.data(), path.size());
    UniqueFd sock(socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0));
    ASSERT_EQ(bind(sock.get(), reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)), 0);

    ::setenv("NOTIFY_SOCKET", path.c_str(), 1);
    EXPECT_TRUE(notify("READY=1\nSTATUS=testing"));
    ::unsetenv("NOTIFY_SOCKET");
    char buf[256] = {};
    const ssize_t n = recv(sock.get(), buf, sizeof(buf) - 1, MSG_DONTWAIT);
    EXPECT_EQ(std::string(buf, n > 0 ? static_cast<std::size_t>(n) : 0), "READY=1\nSTATUS=testing");
    EXPECT_FALSE(notify("READY=1"));  // not under systemd: a no-op
}

TEST(Systemd, NotifySupportsAbstractSockets) {
    const std::string name = "chesscpp-test-" + std::to_string(getpid());
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path + 1, name.data(), name.size());  // sun_path[0] == '\0': abstract
    UniqueFd sock(socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0));
    ASSERT_EQ(bind(sock.get(), reinterpret_cast<const sockaddr*>(&addr), static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + name.size())), 0);
    ::setenv("NOTIFY_SOCKET", ("@" + name).c_str(), 1);
    EXPECT_TRUE(notify("STOPPING=1"));
    ::unsetenv("NOTIFY_SOCKET");
    char buf[64] = {};
    EXPECT_EQ(recv(sock.get(), buf, sizeof(buf), MSG_DONTWAIT), 10);
}

// ---------------------------------------------------------------------------
// Opening book

TEST(Book, BuildWriteMapAndLookUp) {
    TempDir dir;
    auto entries = book_from_openings("e2e4 e7e5\ne2e4 c7c5  # Sicilian\nd2d4\n\n# comment only\n");
    ASSERT_TRUE(entries) << entries.error();
    ASSERT_TRUE(write_book(dir / "b.bin", std::move(*entries)));
    auto book = OpeningBook::open(dir / "b.bin");
    ASSERT_TRUE(book) << book.error();
    EXPECT_EQ(book->size(), 4u);  // start: e2e4 (merged, weight 2), d2d4; after e4: e7e5, c7c5

    const auto start = book->lookup(Position::start());
    ASSERT_EQ(start.size(), 2u);
    EXPECT_EQ(start[0].move, "e2e4");
    EXPECT_EQ(start[0].weight, 2);
    EXPECT_EQ(start[1].move, "d2d4");
    EXPECT_EQ(book->lookup(*Position::from_fen(AfterE4)).size(), 2u);
    EXPECT_TRUE(book->lookup(*Position::from_fen("4k3/8/8/8/8/8/8/4K3 w - - 0 1")).empty());
}

TEST(Book, MoveCountersDoNotChangeTheKey) {
    const auto a = *Position::from_fen(AfterE4);
    const auto b = *Position::from_fen("rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 7 30");
    EXPECT_EQ(book_key(a), book_key(b));
    EXPECT_NE(book_key(a), book_key(Position::start()));
}

TEST(Book, TheDefaultBookPrefersE4) {
    auto book = OpeningBook::open(CHESSCPP_BOOK);
    ASSERT_TRUE(book) << book.error();
    const auto moves = book->lookup(Position::start());
    ASSERT_FALSE(moves.empty());
    EXPECT_EQ(moves.front().move, "e2e4");
}

TEST(Book, RejectsBadFiles) {
    TempDir dir;
    EXPECT_FALSE(OpeningBook::open(dir / "missing.bin"));
    {
        std::ofstream(dir / "tiny.bin") << "abc";
    }
    EXPECT_FALSE(OpeningBook::open(dir / "tiny.bin"));
    {
        std::ofstream(dir / "text.bin") << std::string(64, 'x');
    }
    const auto bad_magic = OpeningBook::open(dir / "text.bin");
    ASSERT_FALSE(bad_magic);
    EXPECT_NE(bad_magic.error().find("magic"), std::string::npos);

    // A valid book with its last entry cut off: the count no longer matches.
    ASSERT_TRUE(write_book(dir / "cut.bin", *book_from_openings("e2e4 e7e5\n")));
    fs::resize_file(dir / "cut.bin", fs::file_size(dir / "cut.bin") - 8);
    const auto cut = OpeningBook::open(dir / "cut.bin");
    ASSERT_FALSE(cut);
    EXPECT_NE(cut.error().find("count"), std::string::npos);
}

TEST(Book, KeepsTheMappingButNoDescriptor) {
    const auto before = list_fds().size();
    auto book = OpeningBook::open(CHESSCPP_BOOK);
    ASSERT_TRUE(book);
    EXPECT_EQ(list_fds().size(), before);  // the fd was closed right after mmap
    std::ifstream maps("/proc/self/maps");
    const std::string all((std::istreambuf_iterator<char>(maps)), std::istreambuf_iterator<char>());
    EXPECT_NE(all.find("book.bin"), std::string::npos);  // ...but the mapping is there
}

// ---------------------------------------------------------------------------
// Plugins

TEST(Plugins, LoadsEveryPluginInADirectory) {
    PluginHost host;
    EXPECT_TRUE(host.load_directory(CHESSCPP_PLUGIN_DIR).empty());
    ASSERT_EQ(host.plugins().size(), 2u);
    EXPECT_EQ(host.plugins()[0].name(), "center");  // sorted by file name
    EXPECT_EQ(host.plugins()[1].name(), "material");
}

TEST(Plugins, MaterialEvaluatesAndAnnotates) {
    PluginHost host;
    ASSERT_TRUE(host.load(fs::path(CHESSCPP_PLUGIN_DIR) / "material.so"));
    const Plugin& m = host.plugins().front();
    EXPECT_EQ(m.evaluate(Start), 0);
    EXPECT_EQ(m.evaluate("4k3/8/8/8/8/8/8/3QK3 w - - 0 1"), 900);
    EXPECT_EQ(m.evaluate("3qk3/8/8/8/8/8/8/4K3 w - - 0 1"), -900);
    const std::string before = "4k3/8/8/3n4/8/8/8/3RK3 w - - 0 1";
    const std::string after = "4k3/8/8/3R4/8/8/8/4K3 b - - 0 1";
    EXPECT_EQ(m.annotate(before, "d1d5", after), "captures a knight");
    EXPECT_EQ(m.annotate(Start, "e2e4", AfterE4), "");
}

TEST(Plugins, RefusesAPluginForAnotherAbi) {
    PluginHost host;
    const auto r = host.load(fs::path(CHESSCPP_TEST_PLUGIN_DIR) / "future_abi.so");
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().find("ABI 99"), std::string::npos) << r.error();
    EXPECT_TRUE(host.plugins().empty());
}

TEST(Plugins, RefusesALibraryWithoutTheEntryPoint) {
    PluginHost host;
    const auto r = host.load(fs::path(CHESSCPP_TEST_PLUGIN_DIR) / "no_entry.so");
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().find("chess_plugin_entry_v1"), std::string::npos) << r.error();
}

TEST(Plugins, ReportsMissingFilesAndDuplicates) {
    PluginHost host;
    EXPECT_FALSE(host.load("/nonexistent/plugin.so"));
    ASSERT_TRUE(host.load(fs::path(CHESSCPP_PLUGIN_DIR) / "center.so"));
    EXPECT_FALSE(host.load(fs::path(CHESSCPP_PLUGIN_DIR) / "center.so"));
    EXPECT_EQ(host.plugins().size(), 1u);
}

TEST(Plugins, PluginEngineTakesTheHangingQueen) {
    PluginHost host;
    host.load_directory(CHESSCPP_PLUGIN_DIR);
    PluginEngine engine(host);
    auto result = engine.search({.fen = "4k3/8/8/3q4/8/8/8/3RK3 w - - 0 1", .multipv = 2}).get();
    EXPECT_EQ(result.bestmove, "d1d5");
    EXPECT_EQ(result.lines.size(), 2u);
}

// ---------------------------------------------------------------------------
// Processes: fork/exec, pidfd, reaping

TEST(Process, ReapsTheExitCode) {
    auto child = spawn({.argv = {"sh", "-c", "exit 3"}});
    ASSERT_TRUE(child) << child.error();
    EXPECT_EQ(reap(*child), 3);
}

TEST(Process, ReportsExecFailureToTheParent) {
    auto child = spawn({.argv = {"/nonexistent/program"}});
    ASSERT_FALSE(child);
    EXPECT_NE(child.error().find("No such file"), std::string::npos) << child.error();
}

TEST(Process, ReportsDeathBySignal) {
    auto child = spawn({.argv = {"sh", "-c", "kill -KILL $$"}});
    ASSERT_TRUE(child);
    EXPECT_EQ(reap(*child), 128 + SIGKILL);
}

TEST(Process, PidfdBecomesReadableWhenTheChildExits) {
    auto child = spawn({.argv = {"sleep", "0.1"}});
    ASSERT_TRUE(child);
    EXPECT_EQ(reap(*child, false).error_or(""), "running");
    EventLoop loop;
    bool exited = false;
    loop.add(child->pidfd.get(), EPOLLIN, [&](std::uint32_t) { exited = true; });
    EXPECT_EQ(loop.run_once(5s), 1);
    EXPECT_TRUE(exited);
    EXPECT_EQ(reap(*child, false), 0);
}

TEST(Process, SignalsThroughThePidfd) {
    auto child = spawn({.argv = {"sleep", "30"}});
    ASSERT_TRUE(child);
    EXPECT_TRUE(send_signal(*child, SIGTERM));
    EXPECT_EQ(reap(*child), 128 + SIGTERM);
}

TEST(Process, TheChildDoesNotInheritOurBlockedSignals) {
    sigset_t term, old;
    sigemptyset(&term);
    sigaddset(&term, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &term, &old);  // like the daemon, for its signalfd
    auto child = spawn({.argv = {"sh", "-c", "kill -TERM $$; sleep 5; exit 0"}});
    pthread_sigmask(SIG_SETMASK, &old, nullptr);
    ASSERT_TRUE(child);
    EXPECT_EQ(reap(*child), 128 + SIGTERM);  // with an inherited mask it would sleep, then exit 0
}

TEST(Process, PassesListeningSocketsTheSystemdWay) {
    TempDir dir;
    UniqueFd sock = listen_unix(dir / "s.sock");
    ASSERT_TRUE(sock);
    auto child = spawn({.argv = {"sh", "-c", R"([ "$LISTEN_PID" = "$$" ] && [ "$LISTEN_FDS" = 1 ] && [ -S /dev/fd/3 ])"},
                        .pass_fds = {sock.get()},
                        .set_listen_pid = true});
    ASSERT_TRUE(child);
    EXPECT_EQ(reap(*child), 0);
}

// ---------------------------------------------------------------------------
// /proc and limits

TEST(Proc, ReadsOurOwnStatus) {
    const auto st = read_proc_status();
    ASSERT_TRUE(st);
    EXPECT_GT(st->rss_kb, 0);
    EXPECT_GE(st->threads, 1);
}

TEST(Proc, SeesTheCloseOnExecFlag) {
    int with[2], without[2];
    ASSERT_EQ(pipe2(with, O_CLOEXEC), 0);
    ASSERT_EQ(pipe(without), 0);  // the leaky way
    UniqueFd a(with[0]), b(with[1]), c(without[0]), d(without[1]);
    const auto fds = list_fds();
    auto find = [&](int fd) { return std::ranges::find(fds, fd, &FdInfo::fd); };
    ASSERT_NE(find(a.get()), fds.end());
    ASSERT_NE(find(c.get()), fds.end());
    EXPECT_TRUE(find(a.get())->cloexec);
    EXPECT_FALSE(find(c.get())->cloexec);
    EXPECT_TRUE(find(a.get())->target.starts_with("pipe:"));
}

TEST(Proc, FindsOurChildren) {
    auto child = spawn({.argv = {"sleep", "30"}});
    ASSERT_TRUE(child);
    const auto kids = child_pids(getpid());
    EXPECT_NE(std::ranges::find(kids, child->pid), kids.end());
    send_signal(*child, SIGKILL);
    reap(*child);
}

TEST(Proc, RaisesTheFileLimitToTheHardLimit) {
    const auto lim = raise_file_limit();
    EXPECT_EQ(lim.soft, lim.hard);
}

// ---------------------------------------------------------------------------
// The server, in-process, edge- and level-triggered

namespace {
// Server::run() on a test thread: an exception there must fail the test, not
// std::terminate the whole program.
void run_reporting_errors(Server& server) {
    try {
        server.run();
    } catch (const std::exception& e) {
        ADD_FAILURE() << "Server::run threw: " << e.what();
    }
}
}  // namespace

class ServerTest : public ::testing::TestWithParam<bool> {
protected:
    void SetUp() override {
        host_.load_directory(CHESSCPP_PLUGIN_DIR);
        engine_ = std::make_unique<PluginEngine>(host_);
        ServerConfig config;
        config.socket_path = dir_ / "a.sock";
        config.book_path = CHESSCPP_BOOK;
        config.edge_triggered = GetParam();
        config.max_line = 1024;
        config.max_pipelined = 4;
        ASSERT_NO_THROW(server_ = std::make_unique<Server>(std::move(config), *engine_, host_));
        thread_ = std::jthread([this] { run_reporting_errors(*server_); });
    }
    void TearDown() override {
        if (!server_) return;
        server_->request_shutdown();
        thread_.join();
    }
    std::string path() const { return dir_ / "a.sock"; }

    TempDir dir_;
    PluginHost host_;
    std::unique_ptr<PluginEngine> engine_;
    std::unique_ptr<Server> server_;
    std::jthread thread_;
};

TEST_P(ServerTest, AnswersPing) {
    Conn c(path());
    ASSERT_TRUE(c.ok());
    EXPECT_EQ(c.ask("ping"), "ok pong");
    EXPECT_EQ(c.ask("ping"), "ok pong");
}

TEST_P(ServerTest, AnswersBookEvalAnnotateAndAnalyze) {
    Conn c(path());
    EXPECT_TRUE(c.ask("book " + Start).starts_with("ok book e2e4 "));
    EXPECT_EQ(c.ask("book 4k3/8/8/8/8/8/8/4K3 w - - 0 1"), "ok book none");
    EXPECT_EQ(c.ask("eval 4k3/8/8/8/8/8/8/3QK3 w - - 0 1"), "ok eval center +0 material +900 total +900");
    EXPECT_EQ(c.ask("annotate d1d5 4k3/8/8/3n4/8/8/8/3RK3 w - - 0 1"), "ok annotate Rxd5 | material: captures a knight");
    EXPECT_TRUE(c.ask("analyze 4k3/8/8/3q4/8/8/8/3RK3 w - - 0 1").starts_with("ok bestmove d1d5 | 1 "));
    EXPECT_TRUE(c.ask("stats").starts_with("ok stats clients=1 "));
}

TEST_P(ServerTest, ReportsErrorsAndKeepsTheConnection) {
    Conn c(path());
    EXPECT_TRUE(c.ask("fly away").starts_with("err unknown request"));
    EXPECT_TRUE(c.ask("eval not-a-fen").starts_with("err invalid FEN"));
    EXPECT_TRUE(c.ask("annotate e2e5 " + Start).starts_with("err illegal move"));
    EXPECT_EQ(c.ask("ping"), "ok pong");
}

TEST_P(ServerTest, RepliesToPipelinedRequestsInOrder) {
    Conn c(path());
    // Ten requests in one write (more than max_pipelined = 4): the server
    // pauses reading, and still answers all of them, in order.
    std::string batch = "analyze " + Start + "\n";
    for (int i = 0; i < 8; ++i) batch += "ping\n";
    batch += "book " + Start + "\n";
    c.send(batch);
    EXPECT_TRUE(c.line().starts_with("ok bestmove "));
    for (int i = 0; i < 8; ++i) EXPECT_EQ(c.line(), "ok pong");
    EXPECT_TRUE(c.line().starts_with("ok book e2e4"));
}

TEST_P(ServerTest, ReassemblesARequestSentByteByByte) {
    Conn c(path());
    for (char ch : std::string("ping\n")) {
        c.send(std::string_view(&ch, 1));
        std::this_thread::sleep_for(2ms);
    }
    EXPECT_EQ(c.line(), "ok pong");
}

TEST_P(ServerTest, AnswersAfterTheClientHalfCloses) {
    Conn c(path());
    c.send("ping\nping\n");
    ASSERT_EQ(shutdown(c.fd(), SHUT_WR), 0);  // "no more requests"
    EXPECT_EQ(c.line(), "ok pong");
    EXPECT_EQ(c.line(), "ok pong");
    EXPECT_EQ(c.line(), "<eof>");  // then the server closes
}

TEST_P(ServerTest, ClosesAfterQuit) {
    Conn c(path());
    EXPECT_EQ(c.ask("quit"), "ok bye");
    EXPECT_EQ(c.line(), "<eof>");
}

TEST_P(ServerTest, RejectsAnOverlongLine) {
    Conn c(path());
    c.send(std::string(5000, 'x'));
    EXPECT_TRUE(c.line().starts_with("err request longer than"));
    // Then the server closes. It hadn't read all our bytes, and closing a
    // socket with unread input resets the connection (ECONNRESET), on Unix
    // sockets as on TCP; so either "end of file" or "reset" is right here.
    const auto end = c.line();
    EXPECT_TRUE(end == "<eof>" || end == "<error>") << end;
}

TEST_P(ServerTest, ServesManyClientsAtOnce) {
    std::vector<std::unique_ptr<Conn>> conns;
    for (int i = 0; i < 50; ++i) {
        conns.push_back(std::make_unique<Conn>(path()));
        ASSERT_TRUE(conns.back()->ok());
        conns.back()->send("ping\n");
    }
    for (auto& c : conns) EXPECT_EQ(c->line(), "ok pong");
}

INSTANTIATE_TEST_SUITE_P(Trigger, ServerTest, ::testing::Values(true, false),
                         [](const auto& info) { return info.param ? "Edge" : "Level"; });

TEST(Server, RefusesToStealALiveSocketButReplacesAStaleOne) {
    TempDir dir;
    PluginHost host;
    PluginEngine engine(host);
    const std::string path = dir / "s.sock";
    {
        UniqueFd live = listen_unix(path);
        ASSERT_TRUE(live);
        EXPECT_THROW(Server({.socket_path = path}, engine, host), std::runtime_error);
    }
    // `live` is closed now, but its socket file is still there: stale.
    ASSERT_TRUE(fs::exists(path));
    EXPECT_NO_THROW(Server({.socket_path = path}, engine, host));
    std::ofstream(dir / "file") << "not a socket";
    EXPECT_THROW(Server({.socket_path = dir / "file"}, engine, host), std::runtime_error);
}

TEST(Server, ShutdownWaitsForAnalysesInFlight) {
    // An engine that answers only when we let it.
    struct SlowEngine final : IEngine {
        std::vector<SearchCallback> pending;
        std::mutex m;
        void search_async(SearchRequest, SearchCallback done) override {
            std::lock_guard lock(m);
            pending.push_back(std::move(done));
        }
        void stop() override {}
        void cancel_pending() override {}
        void finish() {
            std::lock_guard lock(m);
            for (auto& d : pending) d(SearchResult{.bestmove = "e2e4", .lines = {}});
            pending.clear();
        }
    } engine;
    TempDir dir;
    PluginHost host;
    Server server({.socket_path = dir / "s.sock"}, engine, host);
    std::jthread loop([&] { run_reporting_errors(server); });

    Conn busy(dir / "s.sock"), idle(dir / "s.sock");
    busy.send("analyze " + Start + "\n");
    EXPECT_EQ(idle.ask("ping"), "ok pong");  // the loop has seen both clients and the analyze
    server.request_shutdown();
    EXPECT_EQ(idle.line(), "<eof>");                  // nothing pending: closed at once
    EXPECT_FALSE(Conn(dir / "s.sock").ok());          // no longer accepting
    EXPECT_TRUE(eventually([&] { return !fs::exists(dir / "s.sock"); }));
    engine.finish();                                  // the analysis completes...
    EXPECT_EQ(busy.line(), "ok bestmove e2e4");       // ...and is still delivered
    EXPECT_EQ(busy.line(), "<eof>");
    loop.join();                                      // then run() returns
}

// ---------------------------------------------------------------------------
// The real daemon, end to end

namespace {

class Daemon {
public:
    explicit Daemon(std::vector<std::string> args, SpawnOptions extra = {}) {
        extra.argv = {CHESSCPP_ANALYZERD};
        extra.argv.insert(extra.argv.end(), args.begin(), args.end());
        auto c = spawn(extra);
        if (!c) throw std::runtime_error(c.error());
        child_ = std::move(*c);
    }
    ~Daemon() {
        if (child_.pid > 0 && !reap(child_, false)) {
            send_signal(child_, SIGKILL);
            (void)reap(child_);
        }
    }
    const Child& child() const { return child_; }
    pid_t pid() const { return child_.pid; }
    std::expected<int, std::string> stop() {
        send_signal(child_, SIGTERM);
        auto r = reap(child_);
        child_.pid = -1;
        return r;
    }

private:
    Child child_;
};

}  // namespace

TEST(Daemon, ServesFindsItsDataAndStopsCleanlyOnSigterm) {
    TempDir dir;
    const std::string sock = dir / "d.sock";
    Daemon d({"--socket", sock});  // default plugin dir and book: found next to the binary
    ASSERT_TRUE(wait_for_socket(sock));
    Conn c(sock);
    EXPECT_EQ(c.ask("ping"), "ok pong");
    EXPECT_EQ(c.ask("eval " + Start), "ok eval center +0 material +0 total +0");
    EXPECT_TRUE(c.ask("book " + Start).starts_with("ok book e2e4"));

    auto cli = spawn({.argv = {CHESSCPP_ANALYZE, "--socket", sock, "ping"}});
    ASSERT_TRUE(cli);
    EXPECT_EQ(reap(*cli), 0);
    auto cli_err = spawn({.argv = {CHESSCPP_ANALYZE, "--socket", sock, "fly"}});
    ASSERT_TRUE(cli_err);
    EXPECT_EQ(reap(*cli_err), 1);

    EXPECT_EQ(d.stop(), 0);
    EXPECT_FALSE(fs::exists(sock));  // cleaned up its socket file
}

TEST(Daemon, EveryDescriptorItOpensIsCloseOnExec) {
    TempDir dir;
    const std::string sock = dir / "d.sock";
    Daemon d({"--socket", sock});
    ASSERT_TRUE(wait_for_socket(sock));
    Conn c(sock);
    ASSERT_EQ(c.ask("ping"), "ok pong");  // a client connection is open too
    const auto fds = list_fds(d.pid());
    EXPECT_GE(fds.size(), 8u);  // stdio, epoll, signalfd, eventfd, timerfd, listener, client, ...
    for (const auto& f : fds) {
        if (f.fd <= 2) continue;  // stdin/out/err are meant to be inherited
        EXPECT_TRUE(f.cloexec) << "fd " << f.fd << " -> " << f.target << " leaks into children";
    }
}

TEST(Daemon, AcceptsASocketFromSystemdSocketActivation) {
    TempDir dir;
    const std::string sock = dir / "act.sock";
    UniqueFd listener = listen_unix(sock);  // what systemd does for a .socket unit
    ASSERT_TRUE(listener);
    Daemon d({"--no-plugins"}, {.pass_fds = {listener.get()}, .set_listen_pid = true});
    // We can connect at once (the socket exists before the daemon is ready):
    // the connection waits in the backlog until the daemon accepts it.
    Conn c(sock);
    ASSERT_TRUE(c.ok());
    EXPECT_EQ(c.ask("ping"), "ok pong");
    const auto fds = list_fds(d.pid());
    const auto fd3 = std::ranges::find(fds, 3, &FdInfo::fd);
    ASSERT_NE(fd3, fds.end());
    EXPECT_TRUE(fd3->cloexec);  // take_listen_fds() set it
    EXPECT_EQ(d.stop(), 0);
}

TEST(Daemon, TheSupervisorRestartsAKilledWorker) {
    TempDir dir;
    const std::string sock = dir / "sup.sock";
    Daemon sup({"--supervise", "--socket", sock, "--no-plugins"});
    ASSERT_TRUE(wait_for_socket(sock));
    std::vector<pid_t> workers = child_pids(sup.pid());
    ASSERT_EQ(workers.size(), 1u);
    const pid_t first = workers.front();
    ASSERT_EQ(::kill(first, SIGKILL), 0);  // crash the worker

    ASSERT_TRUE(eventually([&] {
        workers = child_pids(sup.pid());
        return workers.size() == 1 && workers.front() != first && Conn(sock).ok();
    }));
    EXPECT_EQ(Conn(sock).ask("ping"), "ok pong");
    EXPECT_EQ(sup.stop(), 0);  // SIGTERM is forwarded; the worker drains and exits 0
    EXPECT_TRUE(child_pids(sup.pid()).empty());
}

TEST(Daemon, SurvivesKill9OfItsEngine) {
    const auto sf = stockfish_path();
    if (!sf) GTEST_SKIP() << "set CHESSCPP_STOCKFISH to run this test";
    TempDir dir;
    const std::string sock = dir / "sf.sock";
    Daemon d({"--socket", sock, "--engine", sf->string(), "--movetime", "100"});
    ASSERT_TRUE(wait_for_socket(sock));
    Conn c(sock);
    EXPECT_TRUE(c.ask("analyze " + Start).starts_with("ok bestmove "));

    const auto engines = child_pids(d.pid());
    ASSERT_EQ(engines.size(), 1u);
    ASSERT_EQ(::kill(engines.front(), SIGKILL), 0);

    // The next search may fail (the engine died under it); the engine client
    // restarts Stockfish and the one after works.
    std::string reply;
    for (int attempt = 0; attempt < 3 && !reply.starts_with("ok"); ++attempt) reply = c.ask("analyze " + Start);
    EXPECT_TRUE(reply.starts_with("ok bestmove ")) << reply;
    const auto now = child_pids(d.pid());
    ASSERT_EQ(now.size(), 1u);
    EXPECT_NE(now.front(), engines.front());
    EXPECT_EQ(d.stop(), 0);
}
