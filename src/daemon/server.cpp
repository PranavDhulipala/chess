#include "daemon/server.hpp"

#include <algorithm>
#include <csignal>
#include <cstring>
#include <format>
#include <stdexcept>
#include <variant>

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "core/notation.hpp"
#include "core/position.hpp"
#include "daemon/log.hpp"
#include "daemon/proc.hpp"
#include "daemon/systemd.hpp"

namespace chess::daemon {

namespace {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

template <typename... Fs>
struct Overloaded : Fs... {
    using Fs::operator()...;
};

sockaddr_un unix_address(const std::string& path) {
    sockaddr_un addr{};
    if (path.empty() || path.size() >= sizeof(addr.sun_path)) {
        throw std::runtime_error("socket path must be 1.." + std::to_string(sizeof(addr.sun_path) - 1) + " bytes: " + path);
    }
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.data(), path.size());
    return addr;
}

// True if something accepts connections on `path` right now.
bool someone_listening(const std::string& path) {
    const sockaddr_un addr = unix_address(path);
    UniqueFd probe(socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0));
    return probe && connect(probe.get(), reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0;
}

UniqueFd open_listener(const std::string& path) {
    // BEGIN SOLUTION(track6): Create a non-blocking, close-on-exec AF_UNIX stream socket; remove a *stale* socket file (refuse if it isn't a socket or someone still listens); bind; listen.
    const sockaddr_un addr = unix_address(path);
    UniqueFd fd(socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0));
    if (!fd) throw_errno("socket");

    // A socket file left behind by a crashed daemon makes bind() fail with
    // EADDRINUSE. Remove it, but never a regular file, and never the socket
    // of a daemon that is still running.
    struct stat st {};
    if (lstat(path.c_str(), &st) == 0) {
        if (!S_ISSOCK(st.st_mode)) throw std::runtime_error(path + " exists and is not a socket");
        if (someone_listening(path)) throw std::runtime_error("another daemon is already listening on " + path);
        unlink(path.c_str());
    }
    // The socket file's permissions come from the umask: whoever can write to
    // it can connect. (With socket activation, SocketMode= in the .socket unit decides.)
    if (bind(fd.get(), reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) throw_errno("bind");
    if (listen(fd.get(), SOMAXCONN) != 0) throw_errno("listen");
    return fd;
    // STUB (void)someone_listening;
    // STUB (void)path;
    // STUB throw std::logic_error("TODO(track6): open_listener");
    // END SOLUTION
}

std::string format_analysis(const SearchOutcome& outcome) {
    if (!outcome) return "err " + outcome.error();
    std::string s = "ok bestmove " + (outcome->bestmove.empty() ? std::string("(none)") : outcome->bestmove);
    for (const auto& line : outcome->lines) {
        s += std::format(" | {} {} d{}", line.multipv, to_string(line.score), line.depth);
        for (const auto& m : line.pv) s += " " + m;
    }
    return s;
}

}  // namespace

void Server::CompletionQueue::push(Completion c) {
    {
        std::lock_guard lock(mutex);
        items.push_back(std::move(c));
    }
    signal_eventfd(event.get());  // after unlocking: the loop may wake and lock at once
}

Server::Server(ServerConfig config, IEngine& engine, const PluginHost& plugins)
    : config_(std::move(config)), engine_(engine), plugins_(plugins), completions_(std::make_shared<CompletionQueue>()) {
    completions_->event = make_eventfd();
    if (config_.listen_fd >= 0) {
        listener_.reset(config_.listen_fd);
        // Sockets from systemd are blocking; an accept loop needs non-blocking.
        const int flags = fcntl(listener_.get(), F_GETFL);
        if (flags < 0 || fcntl(listener_.get(), F_SETFL, flags | O_NONBLOCK) != 0) throw_errno("fcntl(O_NONBLOCK)");
    } else {
        listener_ = open_listener(config_.socket_path);
        owns_socket_file_ = true;
    }
    spare_fd_.reset(::open("/dev/null", O_RDONLY | O_CLOEXEC));
    load_book();

    timer_ = make_timerfd();
    const auto tick = std::clamp(config_.idle_timeout / 4, milliseconds(20), milliseconds(1000));
    arm_timer(timer_.get(), tick, tick);

    loop_.add(listener_.get(), EPOLLIN, [this](std::uint32_t) { on_accept(); });
    loop_.add(completions_->event.get(), EPOLLIN, [this](std::uint32_t) { on_completions(); });
    loop_.add(timer_.get(), EPOLLIN, [this](std::uint32_t) { on_timer(); });
    if (config_.signal_fd >= 0) loop_.add(config_.signal_fd, EPOLLIN, [this](std::uint32_t) { on_signal(); });
}

Server::~Server() {
    // Results that arrive from now on find no client and are dropped.
    engine_.cancel_pending();
    if (listener_ && owns_socket_file_) unlink(config_.socket_path.c_str());
}

void Server::run() {
    log_info("serving on {} ({}-triggered, {} plugin(s), {} book entries)",
             config_.listen_fd >= 0 ? std::string("an inherited socket") : config_.socket_path,
             config_.edge_triggered ? "edge" : "level", plugins_.plugins().size(), book_.size());
    loop_.run();
    log_info("stopped after {} request(s)", requests_);
}

void Server::request_shutdown() {
    completions_->shutdown_requested = true;
    signal_eventfd(completions_->event.get());
}

void Server::load_book() {
    if (config_.book_path.empty()) return;
    auto book = OpeningBook::open(config_.book_path);
    if (!book) {
        log_warning("opening book: {} (keeping the previous one: {} entries)", book.error(), book_.size());
        return;
    }
    book_ = std::move(*book);  // the old mapping is unmapped here
    log_info("opening book {}: {} entries", config_.book_path.string(), book_.size());
}

// ---- connections -----------------------------------------------------------

void Server::on_accept() {
    // BEGIN SOLUTION(track6): accept4(SOCK_NONBLOCK | SOCK_CLOEXEC) until EAGAIN; refuse politely when full or draining; survive EMFILE with the spare-fd trick.
    for (;;) {
        UniqueFd fd(accept4(listener_.get(), nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC));
        if (!fd) {
            if (errno == EINTR || errno == ECONNABORTED) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) return;  // backlog empty
            if ((errno == EMFILE || errno == ENFILE) && spare_fd_) {
                // Out of descriptors: the connection stays in the backlog and the
                // (level-triggered) listener fires again at once: a busy loop.
                // Free our spare fd, accept the connection, close it, re-reserve.
                log_warning("out of file descriptors: refusing a connection");
                spare_fd_.reset();
                UniqueFd victim(accept4(listener_.get(), nullptr, nullptr, SOCK_CLOEXEC));
                spare_fd_.reset(::open("/dev/null", O_RDONLY | O_CLOEXEC));
                continue;
            }
            log_error("{}", errno_message("accept4"));
            return;
        }
        if (draining_ || clients_.size() >= config_.max_clients) {
            static constexpr std::string_view busy = "err server busy\n";
            const ssize_t n = send(fd.get(), busy.data(), busy.size(), MSG_NOSIGNAL | MSG_DONTWAIT);
            (void)n;
            continue;  // UniqueFd closes it
        }
        add_client(std::move(fd));
    }
    // STUB throw std::logic_error("TODO(track6): Server::on_accept");
    // END SOLUTION
}

void Server::add_client(UniqueFd fd) {
    auto c = std::make_unique<Client>();
    c->id = next_client_id_++;
    c->fd = std::move(fd);
    c->in = LineBuffer(config_.max_line);
    c->events = EPOLLIN | EPOLLRDHUP | (config_.edge_triggered ? EPOLLET : 0u);
    c->last_active = Clock::now();
    const std::uint64_t id = c->id;
    // Capture the id, not a pointer or the fd: fds are reused, ids never.
    loop_.add(c->fd.get(), c->events, [this, id](std::uint32_t ev) { on_client_event(id, ev); });
    log_debug("client {} connected", id);
    clients_.emplace(id, std::move(c));
}

void Server::close_client(std::uint64_t id, std::string_view reason) {
    const auto it = clients_.find(id);
    if (it == clients_.end()) return;
    log_debug("client {} closed: {}", id, reason);
    loop_.remove(it->second->fd.get());  // before close
    clients_.erase(it);                  // closes the fd
    maybe_finish();
}

void Server::on_client_event(std::uint64_t id, std::uint32_t events) {
    const auto it = clients_.find(id);
    if (it == clients_.end()) return;
    Client& c = *it->second;
    if (events & EPOLLERR) return close_client(id, "socket error");
    // HUP: both directions are shut down, nobody can read our replies.
    if (events & EPOLLHUP) return close_client(id, "hung up");
    if (events & (EPOLLIN | EPOLLRDHUP)) {
        if (!read_client(c)) return;
    }
    if (events & EPOLLOUT) flush(c);
}

bool Server::read_client(Client& c) {
    // BEGIN SOLUTION(track6): read() into the LineBuffer and handle complete lines. Edge-triggered: loop until EAGAIN. Level-triggered: one read per event. EOF (0): stop reading but still answer. Then flush.
    char buf[4096];
    while (c.reading && c.replies.size() < config_.max_pipelined) {
        const ssize_t n = ::read(c.fd.get(), buf, sizeof(buf));
        if (n > 0) {
            c.last_active = Clock::now();
            c.in.append({buf, static_cast<std::size_t>(n)});
            process_lines(c);
            // Level-triggered: epoll reports us again if more is waiting.
            // Edge-triggered: it will NOT, until new data arrives: keep reading.
            if (!config_.edge_triggered) break;
            continue;
        }
        if (n == 0) {
            // EOF: the client shut down its sending side ("I'm done asking").
            // It may still be reading: answer what it asked, then close.
            c.reading = false;
            break;
        }
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) break;  // drained
        close_client(c.id, errno_message("read"));
        return false;
    }
    return flush(c);
    // STUB close_client(c.id, "TODO(track6): Server::read_client");
    // STUB return false;
    // END SOLUTION
}

void Server::process_lines(Client& c) {
    // Stop at max_pipelined unanswered requests: the rest stays buffered (and
    // in the kernel) until replies go out. That's backpressure per client.
    while (c.reading && c.replies.size() < config_.max_pipelined) {
        auto line = c.in.next_line();
        if (!line) break;
        ++requests_;
        handle_request(c, *line);
        pump_replies(c);  // only replies stuck behind a pending analysis count against the limit
    }
    if (c.reading && c.in.overflowed()) {
        reserve_reply(c);
        reply(c, std::format("err request longer than {} bytes", config_.max_line));
        c.reading = false;
    }
}

bool Server::flush(Client& c) {
    pump_replies(c);
    // BEGIN SOLUTION(track6): send() with MSG_NOSIGNAL until the buffer is empty or EAGAIN; drop the client on errors or if its backlog exceeds max_output; then update the epoll interest.
    while (!c.out.empty()) {
        // MSG_NOSIGNAL: a peer that went away gives EPIPE, not a SIGPIPE that kills us.
        const ssize_t n = ::send(c.fd.get(), c.out.data(), c.out.size(), MSG_NOSIGNAL);
        if (n > 0) {
            c.out.erase(0, static_cast<std::size_t>(n));  // partial writes are normal
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;  // socket buffer full: wait for EPOLLOUT
        close_client(c.id, errno_message("send"));  // EPIPE, ECONNRESET: gone
        return false;
    }
    if (c.out.size() > config_.max_output) {
        close_client(c.id, "slow reader (output backlog too large)");
        return false;
    }
    return update_interest(c);
    // STUB c.out.clear();
    // STUB return update_interest(c);
    // END SOLUTION
}

bool Server::update_interest(Client& c) {
    if (!c.reading && c.out.empty() && c.replies.empty()) {
        close_client(c.id, "done");  // EOF/quit/shutdown and everything answered
        return false;
    }
    const bool can_read = c.reading && c.replies.size() < config_.max_pipelined;
    // Ask for EPOLLOUT only while there is something to send: an idle socket
    // is always writable, and level-triggered EPOLLOUT would wake us forever.
    const std::uint32_t wanted = (can_read ? EPOLLIN | EPOLLRDHUP : 0u) | (c.out.empty() ? 0u : EPOLLOUT) |
                                 (config_.edge_triggered ? EPOLLET : 0u);
    if (wanted != c.events) {
        loop_.modify(c.fd.get(), wanted);  // MOD also re-checks readiness: data already waiting is reported
        c.events = wanted;
    }
    return true;
}

// ---- requests ----------------------------------------------------------------

std::uint64_t Server::reserve_reply(Client& c) {
    c.replies.emplace_back();
    return c.first_seq + c.replies.size() - 1;
}

void Server::reply(Client& c, std::string text) {
    std::ranges::replace(text, '\n', ' ');
    c.replies.back() = std::move(text);
}

void Server::pump_replies(Client& c) {
    // Replies leave in request order: a fast "ping" waits behind a slow "analyze".
    while (!c.replies.empty() && c.replies.front()) {
        c.out += *c.replies.front();
        c.out += '\n';
        c.replies.pop_front();
        ++c.first_seq;
    }
}

std::string Server::stats_line() const {
    const auto st = read_proc_status().value_or(ProcStatus{});
    const auto up = std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - started_).count();
    return std::format("ok stats clients={} requests={} in_flight={} book_entries={} plugins={} rss_kb={} threads={} fds={} uptime_s={}",
                       clients_.size(), requests_, in_flight_, book_.size(), plugins_.plugins().size(), st.rss_kb, st.threads,
                       list_fds().size(), up);
}

void Server::handle_request(Client& c, const std::string& line) {
    reserve_reply(c);
    if (draining_) return reply(c, "err shutting down");
    auto request = parse_request(line);
    if (!request) return reply(c, "err " + request.error());

    auto position = [&](const std::string& fen) -> std::optional<Position> {
        auto pos = Position::from_fen(fen);
        if (!pos) {
            reply(c, "err invalid FEN: " + pos.error());
            return std::nullopt;
        }
        return *pos;
    };

    std::visit(Overloaded{
                   [&](const PingRequest&) { reply(c, "ok pong"); },
                   [&](const StatsRequest&) { reply(c, stats_line()); },
                   [&](const QuitRequest&) {
                       reply(c, "ok bye");
                       c.reading = false;
                   },
                   [&](const BookRequest& r) {
                       const auto pos = position(r.fen);
                       if (!pos) return;
                       std::string s = "ok book";
                       for (const auto& m : book_.lookup(*pos)) s += std::format(" {} {}", m.move, m.weight);
                       reply(c, s == "ok book" ? "ok book none" : s);
                   },
                   [&](const EvalRequest& r) {
                       const auto pos = position(r.fen);
                       if (!pos) return;
                       std::string s = "ok eval";
                       int total = 0;
                       for (const auto& p : plugins_.plugins()) {
                           const auto v = p.evaluate(pos->fen());
                           if (!v) continue;
                           total += *v;
                           s += std::format(" {} {:+}", p.name(), *v);
                       }
                       reply(c, s + std::format(" total {:+}", total));
                   },
                   [&](const AnnotateRequest& r) {
                       const auto pos = position(r.fen);
                       if (!pos) return;
                       const auto move = parse_uci(*pos, r.move);
                       if (!move) return reply(c, "err illegal move " + r.move);
                       const std::string before = pos->fen(), after = pos->after(*move).fen();
                       std::string s = "ok annotate " + to_san(*pos, *move);
                       for (const auto& p : plugins_.plugins()) {
                           if (auto note = p.annotate(before, r.move, after); !note.empty()) s += std::format(" | {}: {}", p.name(), note);
                       }
                       reply(c, s);
                   },
                   [&](const AnalyzeRequest& r) {
                       if (!position(r.fen)) return;
                       // Never block the loop: UciEngine's queue is bounded and
                       // search_async would wait for room. Refuse instead.
                       if (in_flight_ >= config_.max_in_flight) return reply(c, "err busy: too many analyses in flight");
                       const std::uint64_t seq = c.first_seq + c.replies.size() - 1;
                       ++in_flight_;
                       SearchRequest req{.fen = r.fen, .movetime = r.movetime.value_or(config_.default_movetime), .multipv = r.multipv};
                       // Runs on an engine thread (or right here, for PluginEngine).
                       engine_.search_async(std::move(req), [q = completions_, id = c.id, seq](SearchOutcome outcome) {
                           q->push({id, seq, format_analysis(outcome)});
                       });
                   },
               },
               *request);
}

void Server::on_completions() {
    drain_eventfd(completions_->event.get());
    std::vector<Completion> items;
    {
        std::lock_guard lock(completions_->mutex);
        items.swap(completions_->items);
    }
    for (auto& item : items) {
        --in_flight_;
        const auto it = clients_.find(item.client);
        if (it == clients_.end()) continue;  // the client left meanwhile
        Client& c = *it->second;
        if (item.seq < c.first_seq || item.seq - c.first_seq >= c.replies.size()) continue;
        std::ranges::replace(item.reply, '\n', ' ');
        c.replies[item.seq - c.first_seq] = std::move(item.reply);
        // Replies may unblock a client paused at max_pipelined: handle the
        // lines it had already sent, then send.
        pump_replies(c);
        process_lines(c);
        flush(c);
    }
    if (completions_->shutdown_requested.exchange(false)) begin_shutdown("requested");
    maybe_finish();
}

void Server::on_signal() {
    while (const auto sig = read_signal(config_.signal_fd)) {
        switch (*sig) {
            case SIGTERM:
            case SIGINT:
                begin_shutdown(sigabbrev_np(*sig));
                break;
            case SIGHUP:
                notify("RELOADING=1");
                log_info("SIGHUP: reloading the opening book");
                load_book();
                notify("READY=1");
                break;
            default:
                break;
        }
    }
}

void Server::on_timer() {
    read_timer(timer_.get());
    const auto now = Clock::now();
    if (draining_) {
        if (now >= drain_deadline_) {
            log_warning("drain timeout: closing {} client(s) with unfinished work", clients_.size());
            engine_.cancel_pending();
            loop_.stop();
        }
        return;
    }
    std::vector<std::uint64_t> idle;
    for (const auto& [id, c] : clients_) {
        if (c->replies.empty() && c->out.empty() && now - c->last_active > config_.idle_timeout) idle.push_back(id);
    }
    for (const auto id : idle) close_client(id, "idle timeout");
}

void Server::begin_shutdown(std::string_view why) {
    // BEGIN SOLUTION(track6): Graceful shutdown: tell systemd, stop accepting (close the listener, remove our socket file), stop reading requests but finish the ones in flight, and set a drain deadline.
    if (draining_) return;
    draining_ = true;
    log_info("shutting down ({}): {} client(s), {} analysis(es) in flight", why, clients_.size(), in_flight_);
    notify("STOPPING=1");

    // 1. No new connections. With socket activation systemd still holds its
    //    copy of the socket: new clients queue there for the next start.
    loop_.remove(listener_.get());
    listener_.reset();
    if (owns_socket_file_) unlink(config_.socket_path.c_str());

    // 2. No new requests; clients with nothing pending are closed now, the
    //    others when their last reply has been sent.
    std::vector<std::uint64_t> ids;
    for (const auto& [id, c] : clients_) ids.push_back(id);
    for (const auto id : ids) {
        const auto it = clients_.find(id);
        if (it == clients_.end()) continue;
        it->second->reading = false;
        flush(*it->second);
    }

    // 3. But not forever: on_timer gives up at the deadline.
    drain_deadline_ = Clock::now() + config_.drain_timeout;
    maybe_finish();
    // STUB (void)why;
    // STUB loop_.stop();
    // END SOLUTION
}

void Server::maybe_finish() {
    if (draining_ && clients_.empty()) loop_.stop();
}

}  // namespace chess::daemon
