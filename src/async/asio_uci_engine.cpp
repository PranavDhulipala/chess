#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif

#include "async/asio_uci_engine.hpp"

#include <asio/as_tuple.hpp>
#include <asio/bind_cancellation_slot.hpp>
#include <asio/cancellation_signal.hpp>
#include <asio/co_spawn.hpp>
#include <asio/detached.hpp>
#include <asio/experimental/awaitable_operators.hpp>
#include <asio/io_context.hpp>
#include <asio/post.hpp>
#include <asio/read_until.hpp>
#include <asio/steady_timer.hpp>
#include <asio/strand.hpp>
#include <asio/this_coro.hpp>
#include <asio/use_awaitable.hpp>
#include <asio/write.hpp>
#include <algorithm>
#include <deque>
#include <format>
#include <future>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

#include "async/async_process.hpp"
#include "core/position.hpp"

namespace chess::async {

namespace {
using asio::awaitable;
using namespace asio::experimental::awaitable_operators;  // a || b, a && b
using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

// Completion token: "co_await this, and give me (error_code, results...) as a
// tuple instead of throwing". Errors are expected here (EOF, cancellation).
constexpr auto use_tuple = asio::as_tuple(asio::use_awaitable);

enum class ReadError { Timeout, Closed };

constexpr std::size_t max_queued = 256;
}  // namespace

struct AsioUciEngine::Impl {
    struct Pending {
        SearchRequest request;
        SearchCallback done;
    };

    // One running engine process. Shared with the writer coroutine, so a
    // retired session stays alive until its last write has finished.
    struct Session {
        std::unique_ptr<AsyncChildProcess> process;
        std::string read_buffer;          // bytes read but not yet split into lines
        std::deque<std::string> outbox;   // lines waiting to be written
        bool writing = false;             // a writer coroutine is running
    };

    explicit Impl(Options o) : options(std::move(o)) {}

    // --- on the strand only -------------------------------------------------
    awaitable<void> worker(std::promise<std::expected<void, std::string>> started);
    awaitable<std::expected<void, std::string>> launch();
    awaitable<SearchOutcome> run_search(SearchRequest request);  // by value: see the lab
    awaitable<std::expected<std::string, ReadError>> read_line(Clock::time_point deadline);
    awaitable<std::optional<std::string>> wait_for_line(std::string_view prefix, Clock::time_point deadline);
    awaitable<void> close_session();
    awaitable<void> write_loop(std::shared_ptr<Session> s);
    void send(std::string command);
    void retire_session();
    void set_option(const std::string& name, const std::string& value);
    void apply_strength(const Strength& s);

    // --- any thread ---------------------------------------------------------
    std::optional<Pending> take_next();
    bool is_closed() const;

    Options options;
    asio::io_context io{1};  // concurrency hint: one thread runs it
    asio::strand<asio::io_context::executor_type> strand = asio::make_strand(io);
    asio::steady_timer wake{strand};          // a "condition variable": cancelled to wake the worker
    asio::cancellation_signal worker_cancel;  // emitted by the destructor if the worker hangs
    std::promise<void> worker_done;
    std::future<void> worker_done_future = worker_done.get_future();

    std::shared_ptr<Session> session;                   // strand only
    std::map<std::string, std::string> option_cache;    // strand only

    mutable std::mutex mutex;  // guards the members below
    std::deque<Pending> inbox;
    bool closed = false;
    std::string name;
    int restarts = 0;

    std::jthread io_thread;  // runs io.run(); joined by ~AsioUciEngine
};

// ---------------------------------------------------------------------------
// Public interface

AsioUciEngine::AsioUciEngine(Options options) : impl_(std::make_unique<Impl>(std::move(options))) {}

std::expected<std::unique_ptr<AsioUciEngine>, std::string> AsioUciEngine::start(Options options) {
    std::unique_ptr<AsioUciEngine> engine(new AsioUciEngine(std::move(options)));
    Impl& impl = *engine->impl_;
    std::promise<std::expected<void, std::string>> started;
    auto started_future = started.get_future();
    // The worker is bound to a cancellation slot, so the destructor can cancel
    // whatever it is waiting on. The completion handler runs when it ends.
    asio::co_spawn(impl.strand, impl.worker(std::move(started)),
                   asio::bind_cancellation_slot(impl.worker_cancel.slot(),
                                                [&impl](std::exception_ptr) { impl.worker_done.set_value(); }));
    impl.io_thread = std::jthread([&impl] { impl.io.run(); });
    std::expected<void, std::string> ok = std::unexpected(std::string("the engine thread ended early"));
    try {
        ok = started_future.get();
    } catch (const std::future_error&) {
    }
    if (!ok) return std::unexpected(ok.error());
    return engine;
}

AsioUciEngine::~AsioUciEngine() {
    Impl& impl = *impl_;
    std::deque<Impl::Pending> dropped;
    {
        std::lock_guard lock(impl.mutex);
        impl.closed = true;  // no new requests
        dropped.swap(impl.inbox);
    }
    for (auto& p : dropped) p.done(std::unexpected(std::string("cancelled")));

    // Ask nicely: finish the running search early; the worker then sees
    // `closed`, sends "quit" and returns.
    asio::post(impl.strand, [&impl] {
        impl.send("stop");
        impl.wake.cancel();
    });
    if (impl.worker_done_future.wait_for(impl.options.shutdown_grace) != std::future_status::ready) {
        // Hung engine: cancel the operation the worker is waiting on. The
        // cancellation travels into the read/timer race inside read_line.
        asio::post(impl.strand, [&impl] { impl.worker_cancel.emit(asio::cancellation_type::terminal); });
        impl.worker_done_future.wait_for(impl.options.shutdown_grace);
    }
    impl.io.stop();  // anything left (a writer stuck on a dead pipe) is abandoned
    if (impl.io_thread.joinable()) impl.io_thread.join();
    // ~Impl: ~Session kills the process if it is still there.
}

void AsioUciEngine::search_async(SearchRequest request, SearchCallback done) {
    Impl& impl = *impl_;
    std::string error;
    {
        std::lock_guard lock(impl.mutex);
        if (impl.closed) {
            error = "the engine is shut down";
        } else if (impl.inbox.size() >= max_queued) {
            error = "too many searches queued";  // backpressure: refuse instead of growing forever
        } else {
            impl.inbox.push_back({std::move(request), std::move(done)});
        }
    }
    if (!error.empty()) return done(std::unexpected(error));  // never call back under our lock
    asio::post(impl.strand, [&impl] { impl.wake.cancel(); });
}

void AsioUciEngine::stop() {
    asio::post(impl_->strand, [impl = impl_.get()] { impl->send("stop"); });
}

void AsioUciEngine::cancel_pending() {
    std::deque<Impl::Pending> dropped;
    {
        std::lock_guard lock(impl_->mutex);
        dropped.swap(impl_->inbox);
    }
    for (auto& p : dropped) p.done(std::unexpected(std::string("cancelled")));
    stop();
}

std::string AsioUciEngine::name() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->name;
}

int AsioUciEngine::restarts() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->restarts;
}

// ---------------------------------------------------------------------------
// The worker coroutine and its helpers (all on the strand)

std::optional<AsioUciEngine::Impl::Pending> AsioUciEngine::Impl::take_next() {
    std::lock_guard lock(mutex);
    if (inbox.empty()) return std::nullopt;
    Pending p = std::move(inbox.front());
    inbox.pop_front();
    return p;
}

bool AsioUciEngine::Impl::is_closed() const {
    std::lock_guard lock(mutex);
    return closed;
}

awaitable<void> AsioUciEngine::Impl::worker(std::promise<std::expected<void, std::string>> started) {
    {
        std::expected<void, std::string> ok = std::unexpected(std::string("cancelled"));
        try {
            ok = co_await launch();
        } catch (const std::exception& e) {
            ok = std::unexpected(std::string(e.what()));
        }
        const bool launched = ok.has_value();
        started.set_value(std::move(ok));
        if (!launched) co_return;
    }

    // BEGIN SOLUTION(track5): Loop: take a request or wait on the wake timer; run the search; restart a broken engine; always call the callback once. At the end, quit politely.
    for (;;) {
        auto pending = take_next();
        if (!pending) {
            if (is_closed()) break;
            wake.expires_at(Clock::time_point::max());
            co_await wake.async_wait(use_tuple);  // ends early when search_async cancels the timer
            continue;
        }
        SearchOutcome outcome = std::unexpected(std::string("cancelled"));
        try {
            if (!session) {  // the last restart failed: try again now
                if (auto ok = co_await launch(); !ok) outcome = std::unexpected("the engine is not running: " + ok.error());
            }
            if (session) {
                outcome = co_await run_search(std::move(pending->request));
                if (!outcome && outcome.error().starts_with("engine:")) {
                    // Crashed or hung: replace the process so the next search works.
                    retire_session();
                    if (!is_closed() && co_await launch()) {
                        std::lock_guard lock(mutex);
                        ++restarts;
                    }
                }
            }
        } catch (const std::exception&) {
            // Cancelled by the destructor (operation_aborted): still report.
        }
        try {
            pending->done(std::move(outcome));
        } catch (...) {
            // A throwing callback must not end the worker. The caller's bug.
        }
    }
    co_await close_session();
    // STUB co_return;
    // END SOLUTION
}

awaitable<std::expected<void, std::string>> AsioUciEngine::Impl::launch() {
    auto process = AsyncChildProcess::spawn(strand, options.exe);
    if (!process) co_return std::unexpected(process.error());
    session = std::make_shared<Session>();
    session->process = std::move(*process);
    option_cache.clear();

    send("uci");
    std::string engine_name;
    const auto deadline = Clock::now() + options.startup_timeout;
    for (;;) {
        auto line = co_await read_line(deadline);
        if (!line) {
            retire_session();
            co_return std::unexpected(std::string("the engine did not answer \"uci\" (is it a UCI engine?)"));
        }
        if (line->starts_with("id name ")) engine_name = line->substr(8);
        if (*line == "uciok") break;
    }
    {
        std::lock_guard lock(mutex);
        name = engine_name;
    }
    set_option("Threads", std::to_string(options.threads));
    set_option("Hash", std::to_string(options.hash_mb));
    send("isready");
    if (!co_await wait_for_line("readyok", Clock::now() + options.startup_timeout)) {
        retire_session();
        co_return std::unexpected(std::string("the engine did not answer \"isready\""));
    }
    co_return std::expected<void, std::string>{};
}

awaitable<SearchOutcome> AsioUciEngine::Impl::run_search(SearchRequest request) {
    // Stockfish crashes on impossible positions: check with our own rules first.
    if (auto pos = Position::from_fen(request.fen); !pos) co_return std::unexpected("invalid position: " + pos.error());

    apply_strength(request.strength);
    set_option("MultiPV", std::to_string(std::max(1, request.multipv)));
    send("isready");
    if (!co_await wait_for_line("readyok", Clock::now() + options.startup_timeout))
        co_return std::unexpected(std::string("engine: no answer to isready"));

    send("position fen " + request.fen);
    send(std::format("go movetime {}", request.movetime.count()));

    std::map<int, InfoLine> lines;  // latest line for each multipv index
    auto deadline = Clock::now() + request.movetime + options.search_margin;
    bool stop_sent = false;
    for (;;) {
        auto line = co_await read_line(deadline);
        if (!line) {
            if (line.error() == ReadError::Closed) co_return std::unexpected(std::string("engine: exited unexpectedly"));
            if (stop_sent) co_return std::unexpected(std::string("engine: stopped responding"));
            send("stop");  // give it one chance to finish
            stop_sent = true;
            deadline = Clock::now() + milliseconds(2000);
            continue;
        }
        if (auto info = parse_info(*line)) {
            const int k = info->multipv;
            if (!info->pv.empty() || !lines.contains(k)) lines[k] = std::move(*info);
        } else if (auto best = parse_bestmove(*line)) {
            SearchResult result;
            result.bestmove = std::move(best->move);
            for (auto& [index, line_info] : lines) result.lines.push_back(std::move(line_info));
            co_return result;
        }
    }
}

awaitable<std::expected<std::string, ReadError>> AsioUciEngine::Impl::read_line(
    Clock::time_point deadline) {
    auto s = session;  // keep the session alive while we are suspended
    if (!s) co_return std::unexpected(ReadError::Closed);
    // BEGIN SOLUTION(track5): Race async_read_until('\n') against a deadline timer with ||: the loser is cancelled. Then cut the line off the buffer.
    asio::steady_timer timer(co_await asio::this_coro::executor, deadline);
    auto result = co_await (asio::async_read_until(s->process->out(), asio::dynamic_buffer(s->read_buffer), '\n', use_tuple) ||
                            timer.async_wait(use_tuple));
    if (result.index() == 1) co_return std::unexpected(ReadError::Timeout);
    const auto [ec, n] = std::get<0>(result);
    if (ec) co_return std::unexpected(ReadError::Closed);  // eof, broken pipe, or cancelled
    std::string line = s->read_buffer.substr(0, n - 1);
    s->read_buffer.erase(0, n);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    co_return line;
    // STUB (void)deadline;
    // STUB co_return std::unexpected(ReadError::Closed);
    // END SOLUTION
}

awaitable<std::optional<std::string>> AsioUciEngine::Impl::wait_for_line(std::string_view prefix,
                                                                         Clock::time_point deadline) {
    for (;;) {
        auto line = co_await read_line(deadline);
        if (!line) co_return std::nullopt;
        if (line->starts_with(prefix)) co_return std::move(*line);
    }
}

awaitable<void> AsioUciEngine::Impl::close_session() {
    if (!session) co_return;
    send("quit");
    // Polite first: read until it exits (end of file) or a second passes. Then force it.
    const auto deadline = Clock::now() + milliseconds(1000);
    while (co_await read_line(deadline)) {
    }
    retire_session();
}

void AsioUciEngine::Impl::retire_session() {
    if (!session) return;
    session->process->kill();  // closes the pipes: a pending write completes with an error
    session.reset();
}

void AsioUciEngine::Impl::send(std::string command) {
    // BEGIN SOLUTION(track5): Queue the line; if no writer coroutine is running for this session, start one. Never two async_writes on one stream at once.
    if (!session) return;
    session->outbox.push_back(std::move(command) + "\n");
    if (!session->writing) {
        session->writing = true;
        asio::co_spawn(strand, write_loop(session), asio::detached);
    }
    // STUB (void)command;
    // END SOLUTION
}

awaitable<void> AsioUciEngine::Impl::write_loop(std::shared_ptr<Session> s) {
    while (!s->outbox.empty()) {
        // Move the line into our frame: the buffer must outlive the write.
        std::string data = std::move(s->outbox.front());
        s->outbox.pop_front();
        auto [ec, written] = co_await asio::async_write(s->process->in(), asio::buffer(data), use_tuple);
        (void)written;
        if (ec) {
            s->outbox.clear();  // the process is gone; reads will notice
            break;
        }
    }
    s->writing = false;
}

void AsioUciEngine::Impl::set_option(const std::string& option, const std::string& value) {
    auto it = option_cache.find(option);
    if (it != option_cache.end() && it->second == value) return;  // already set: don't resend
    send(std::format("setoption name {} value {}", option, value));
    option_cache[option] = value;
}

void AsioUciEngine::Impl::apply_strength(const Strength& s) {
    if (s.elo) {
        set_option("Skill Level", "20");
        set_option("UCI_LimitStrength", "true");
        set_option("UCI_Elo", std::to_string(*s.elo));
    } else {
        set_option("UCI_LimitStrength", "false");
        set_option("Skill Level", std::to_string(s.skill_level));
    }
}

}  // namespace chess::async
