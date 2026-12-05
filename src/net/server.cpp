#include "net/asio_util.hpp"  // first (Windows macros)
#include "net/server.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <deque>
#include <format>
#include <mutex>
#include <random>
#include <thread>
#include <unordered_map>
#include <vector>

#include <asio/thread_pool.hpp>
#include <nlohmann/json.hpp>

#include "net/codec.hpp"
#include "net/http.hpp"
#include "net/resilience.hpp"

namespace chess::net {

namespace {

using Strand = asio::strand<asio::io_context::executor_type>;

// Something that can receive pushes: a protocol connection or a WebSocket spectator.
class Peer {
public:
    virtual ~Peer() = default;
    virtual void deliver(const Envelope& envelope) = 0;  // any thread
};

// A statistic: an atomic for stats() (track 8), mirrored into a Prometheus
// counter or gauge (track 12) once the server has attached one.
struct Stat {
    std::atomic<std::uint64_t> n{0};
    ops::Counter* counter = nullptr;
    ops::Gauge* gauge = nullptr;
    void operator++() {
        ++n;
        if (counter) counter->inc();
        if (gauge) gauge->inc();
    }
    void operator--() {
        --n;
        if (gauge) gauge->dec();
    }
    Stat& operator+=(std::uint64_t k) {
        n += k;
        if (counter) counter->inc(static_cast<double>(k));
        return *this;
    }
    std::uint64_t load() const { return n.load(); }
    operator std::uint64_t() const { return n.load(); }
};

struct Counters {
    Stat accepted, active, frames, bad_frames, rate_limited, idle_timeouts, slow_consumers, tls_failures, http_requests,
        websocket_sessions, events_published;
};

// Prometheus instruments, looked up once (a registry lookup takes a lock).
struct Instruments {
    ops::Counter* moves = nullptr;
    ops::Histogram* move_latency = nullptr;
    ops::Counter* games_finished = nullptr;
    ops::Gauge* games_active = nullptr;
    ops::Gauge* ready = nullptr;
    ops::Gauge* draining = nullptr;
    ops::Counter* dropped = nullptr;  // fault injection
    std::array<ops::Counter*, std::variant_size_v<Message>> requests{};
};

// The W3C traceparent header: "00-<32 hex trace id>-<16 hex parent id>-<flags>".
std::string trace_id_from_traceparent(std::string_view header) {
    if (header.size() >= 55 && header.substr(0, 3) == "00-" && header[35] == '-') {
        const std::string id(header.substr(3, 32));
        if (ops::is_hex_id(id, 32)) return id;
    }
    return {};
}

nlohmann::json to_json(const storage::GameRecord& g) {
    return {{"id", g.id},         {"white", g.white},   {"black", g.black},         {"event", g.event},
            {"result", g.result}, {"moves", g.moves},   {"start_fen", g.start_fen}, {"created_at", g.created_at}};
}
nlohmann::json to_json(const GameState& g) {
    return {{"game_id", g.game_id}, {"white", g.white}, {"black", g.black},
            {"fen", g.fen},         {"moves", g.moves}, {"result", g.result}};
}

template <typename T>
std::optional<T> parse_int(std::string_view s) {
    T value{};
    const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), value);
    if (ec != std::errc{} || p != s.data() + s.size()) return std::nullopt;
    return value;
}

// A page a browser can open to spectate: http://host:port/?game=1
constexpr std::string_view SpectatorPage = R"(<!doctype html>
<html><head><meta charset="utf-8"><title>chess_server</title></head>
<body style="font-family: monospace">
<h1>chess_server</h1>
<div id="games"></div><pre id="log"></pre>
<script>
const log = (s) => document.getElementById('log').textContent += s + '\n';
const game = new URLSearchParams(location.search).get('game');
if (!game) {
  fetch('/api/live').then(r => r.json()).then(gs => {
    document.getElementById('games').innerHTML = gs.length ? gs.map(g =>
      `<a href="?game=${g.game_id}">game ${g.game_id}: ${g.white} vs ${g.black}</a>`).join('<br>') : 'no live games';
  });
} else {
  const ws = new WebSocket(`${location.protocol === 'https:' ? 'wss' : 'ws'}://${location.host}/ws/games/${game}`);
  ws.onmessage = (e) => {
    const m = JSON.parse(e.data);
    if (m.type === 'game_state') log(`game ${m.game_id}: ${m.white} vs ${m.black}, moves: ${m.moves.join(' ')}`);
    if (m.type === 'move_played') log(`${m.ply}. ${m.uci}   ${m.fen}`);
    if (m.type === 'game_over') log(`game over: ${m.result} (${m.reason})`);
  };
  ws.onclose = () => log('-- disconnected');
}
</script></body></html>
)";

}  // namespace

struct ChessServer::Impl {
    Impl(ServerOptions o, GameService& s)
        : options(std::move(o)),
          service(s),
          own_metrics(options.metrics ? nullptr : ops::MetricsRegistry::create()),
          metrics(options.metrics ? *options.metrics : *own_metrics) {
        attach_metrics();
        publish = options.on_game_saved;
        if (!publish) {
            publish = [this](const storage::OutboxEvent& e) {
                log(std::format("outbox: {} #{} {}", e.topic, e.id, e.payload));
                return true;
            };
        }
    }

    ServerOptions options;
    GameService& service;
    std::unique_ptr<ops::MetricsRegistry> own_metrics;
    ops::MetricsRegistry& metrics;
    Instruments instruments;
    storage::Publisher publish;
    std::atomic<bool> draining{false};
    Counters counters;  // declared before io: connections destroyed with io still count

    std::mutex registry_mutex;
    std::unordered_map<std::string, std::vector<std::weak_ptr<Peer>>> by_user;
    std::unordered_map<GameNo, std::vector<std::weak_ptr<Peer>>> spectators;
    std::vector<std::weak_ptr<Peer>> all_connections;

    asio::thread_pool hash_pool{2};  // password hashing: slow on purpose, kept off the I/O threads
    asio::io_context io;
    std::optional<tcp::acceptor> plain_acceptor;
    std::optional<tcp::acceptor> tls_acceptor;
    std::shared_ptr<asio::ssl::context> tls;
    std::vector<std::thread> threads;
    std::atomic<bool> stopped{false};
    std::uint16_t plain_port = 0;
    std::uint16_t secure_port = 0;

    void log(std::string_view text) {
        if (options.log) options.log(text);
    }

    // The version this server speaks at most, now: the flag protocol.v2=false
    // turns v2 off at runtime (a kill switch if v2 misbehaves in production).
    std::uint32_t max_version() const {
        std::uint32_t v = options.max_protocol_version;
        if (options.flags && !options.flags->enabled("protocol.v2", true)) v = std::min<std::uint32_t>(v, 1);
        return std::max(v, MinProtocolVersion);
    }

    void attach_metrics() {
        auto& m = metrics;
        counters.accepted.counter = &m.counter("chess_connections_accepted_total", "TCP connections accepted.");
        counters.active.gauge = &m.gauge("chess_connections_active", "Open connections (protocol, HTTP, WebSocket).");
        counters.bad_frames.counter = &m.counter("chess_bad_frames_total", "Malformed frames (the connection is closed).");
        counters.rate_limited.counter = &m.counter("chess_rate_limited_total", "Requests refused by the per-connection rate limit.");
        counters.idle_timeouts.counter = &m.counter("chess_idle_timeouts_total", "Connections closed for being idle.");
        counters.slow_consumers.counter = &m.counter("chess_slow_consumers_total", "Connections dropped for not reading.");
        counters.tls_failures.counter = &m.counter("chess_tls_failures_total", "Failed TLS handshakes.");
        counters.http_requests.counter = &m.counter("chess_http_requests_total", "HTTP requests (REST, metrics, WebSocket upgrades).");
        counters.events_published.counter = &m.counter("chess_outbox_published_total", "Outbox events published.");
        counters.websocket_sessions.counter = &m.counter("chess_websocket_sessions_total", "WebSocket spectator sessions.");
        instruments.moves = &m.counter("chess_moves_total", "Moves played.");
        instruments.move_latency = &m.histogram("chess_move_latency_seconds", "Time to handle a move request (decode to reply).",
                                                ops::latency_buckets());
        instruments.games_finished = &m.counter("chess_games_finished_total", "Games ended (any result, aborted included).");
        instruments.games_active = &m.gauge("chess_games_active", "Games in progress.");
        instruments.ready = &m.gauge("chess_ready", "1 if GET /api/ready answers 200.");
        instruments.draining = &m.gauge("chess_draining", "1 while the server drains for shutdown.");
        instruments.dropped = &m.counter("chess_faults_injected_total", "Faults injected by the drill flags.", {{"fault", "drop_connection"}});
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            ((instruments.requests[I] = &m.counter("chess_requests_total", "Protocol requests by message type.",
                                                   {{"type", std::string(std::variant_alternative_t<I, Message>::type_name)}})),
             ...);
        }(std::make_index_sequence<std::variant_size_v<Message>>{});
        m.gauge("chess_build_info", "Always 1; the labels say what is running.", {{"version", options.version}}).set(1);
    }

    void count_error(std::uint32_t code) {
        metrics.counter("chess_errors_total", "Error replies by code.", {{"code", std::string(to_string(static_cast<ErrorCode>(code)))}}).inc();
    }

    void count_finished(const std::vector<Notice>& notices) {
        for (const auto& n : notices) {
            if (std::holds_alternative<GameOver>(n.message) && !n.users.empty()) instruments.games_finished->inc();
        }
    }

    bool is_ready() const {
        if (draining) return false;
        return options.health ? options.health->ready() : true;
    }

    std::string render_metrics() {
        instruments.games_active->set(service.live_game_count());
        instruments.ready->set(is_ready() ? 1 : 0);
        instruments.draining->set(draining ? 1 : 0);
        return metrics.render();
    }

    void subscribe(std::vector<std::weak_ptr<Peer>>& list, std::weak_ptr<Peer> peer) {
        std::erase_if(list, [](const auto& w) { return w.expired(); });
        list.push_back(std::move(peer));
    }
    void subscribe_user(const std::string& user, std::weak_ptr<Peer> peer) {
        std::lock_guard lock(registry_mutex);
        subscribe(by_user[user], std::move(peer));
    }
    void subscribe_game(GameNo game, std::weak_ptr<Peer> peer) {
        std::lock_guard lock(registry_mutex);
        subscribe(spectators[game], std::move(peer));
    }

    // Pushes notices to the users' connections and the game's spectators.
    void deliver(const std::vector<Notice>& notices) {
        for (const auto& notice : notices) {
            std::vector<std::shared_ptr<Peer>> targets;
            {
                std::lock_guard lock(registry_mutex);
                for (const auto& user : notice.users) {
                    if (const auto it = by_user.find(user); it != by_user.end()) {
                        for (const auto& w : it->second) {
                            if (auto p = w.lock()) targets.push_back(std::move(p));
                        }
                    }
                }
                if (notice.game_id != 0) {
                    if (const auto it = spectators.find(notice.game_id); it != spectators.end()) {
                        for (const auto& w : it->second) {
                            if (auto p = w.lock()) targets.push_back(std::move(p));
                        }
                    }
                }
            }
            const Envelope envelope{0, notice.message};
            for (const auto& peer : targets) peer->deliver(envelope);  // outside the lock
        }
    }

    awaitable<void> accept_loop(tcp::acceptor& acceptor, bool secure);
    awaitable<void> outbox_loop();
};

namespace {

class Connection final : public Peer, public std::enable_shared_from_this<Connection> {
public:
    using Impl = ChessServer::Impl;

    Connection(Impl& server, Stream stream, Strand strand)
        : server_(server),
          opts_(server.options),
          stream_(std::move(stream)),
          strand_(std::move(strand)),
          wake_(strand_),
          ping_timer_(strand_),
          bucket_(server.options.rate_per_second, server.options.rate_burst) {}

    // The whole life of a connection. Takes `self` by value: the coroutine
    // frame keeps the connection alive until it returns.
    static awaitable<void> run(std::shared_ptr<Connection> self) {
        ++self->server_.counters.active;
        co_await (self->serve() && self->write_loop());
        --self->server_.counters.active;
    }

    void deliver(const Envelope& envelope) override {
        asio::post(strand_, [self = shared_from_this(), bytes = encode(envelope)]() mutable { self->enqueue(std::move(bytes)); });
    }

    // Sends what is queued, then closes the connection (any thread).
    void flush_and_close() {
        asio::post(strand_, [self = shared_from_this()] {
            if (!self->closed_) self->close_after_flush();
        });
    }

    const Strand& strand() const { return strand_; }

    void close() {  // strand only
        if (closed_) return;
        closed_ = true;
        stream_.close();
        wake_.cancel();
        ping_timer_.cancel();
    }

private:
    enum class Mode { Binary, WebSocket };

    // --- writing -------------------------------------------------------------
    // Queues bytes for the writer (strand only).
    void enqueue(std::string bytes) {
        if (closed_ || closing_) return;
        // BEGIN SOLUTION(track8): Backpressure: if max_send_queue messages are already waiting, this client is a slow consumer: count it (counters.slow_consumers), log and close(). Otherwise queue the bytes and wake the writer (cancel wake_).
        if (queue_.size() >= opts_.max_send_queue) {
            ++server_.counters.slow_consumers;
            server_.log(std::format("slow consumer: {} messages queued, disconnecting {}", queue_.size(), user_));
            close();
            return;
        }
        queue_.push_back(std::move(bytes));
        wake_.cancel();
        // STUB queue_.push_back(std::move(bytes));  // unbounded: one stuck client can eat all the memory
        // STUB wake_.cancel();
        // END SOLUTION
    }

    // Sends what is queued, then closes the connection.
    void close_after_flush() {
        closing_ = true;
        wake_.cancel();
    }

    // In the connection's mode and negotiated protocol version.
    std::string encode(const Envelope& envelope) const {
        const std::uint32_t v = version_.load();
        return mode_.load() == Mode::WebSocket ? ws_encode(WsOpcode::Text, encode_json(envelope, v))
                                               : encode_frame(encode_binary(envelope, v));
    }

    void send(std::uint32_t request_id, Message message) {
        if (const auto* e = std::get_if<Error>(&message)) server_.count_error(e->code);
        enqueue(encode(Envelope{request_id, std::move(message)}));
    }

    // One writer per connection: writes never interleave, and a slow socket
    // makes the queue grow (bounded by enqueue) instead of blocking readers.
    awaitable<void> write_loop() {
        for (;;) {
            while (queue_.empty() && !closed_ && !closing_) {
                wake_.expires_at(asio::steady_timer::time_point::max());
                co_await wake_.async_wait(use_tuple);  // woken by cancel()
            }
            if (closed_ || queue_.empty()) break;  // closed, or closing with nothing left to send
            const std::string bytes = std::move(queue_.front());
            queue_.pop_front();
            auto [ec, n] = co_await write_with_timeout(stream_, asio::buffer(bytes), opts_.write_timeout);
            if (ec) {
                if (ec == asio::error::timed_out) {
                    ++server_.counters.slow_consumers;  // the peer stopped reading
                    server_.log("write timed out: disconnecting a client that doesn't read");
                }
                break;
            }
        }
        close();
    }

    // --- reading -------------------------------------------------------------
    awaitable<void> serve() {
        if (stream_.is_tls()) {
            const auto ec = co_await handshake_with_timeout(stream_, asio::ssl::stream_base::server, opts_.handshake_timeout);
            if (ec) {
                ++server_.counters.tls_failures;
                server_.log("TLS handshake failed: " + ec.message());
                close();
                co_return;
            }
        }
        // Sniff the first bytes: HTTP starts with a method in capitals; a
        // binary frame starts with the length's high byte (0 for < 16 MB).
        std::array<char, 4096> buffer;
        auto [ec, n] = co_await read_with_timeout(stream_, asio::buffer(buffer), opts_.idle_timeout);
        if (ec) {
            if (ec == asio::error::timed_out) ++server_.counters.idle_timeouts;
            close();
            co_return;
        }
        std::string first(buffer.data(), n);
        if (first[0] >= 'A' && first[0] <= 'Z') {
            co_await serve_http(std::move(first));
        } else {
            co_await serve_binary(std::move(first));
        }
        if (!closing_) close();
    }

    // Reads into `data`; false on error/timeout (counted).
    awaitable<bool> read_more(std::string& data) {
        std::array<char, 4096> buffer;
        auto [ec, n] = co_await read_with_timeout(stream_, asio::buffer(buffer), opts_.idle_timeout);
        if (ec) {
            if (ec == asio::error::timed_out) {
                ++server_.counters.idle_timeouts;
                server_.log(std::format("idle for {} ms: closing", opts_.idle_timeout.count()));
            }
            co_return false;
        }
        data.append(buffer.data(), n);
        co_return true;
    }

    awaitable<void> serve_binary(std::string initial) {
        FrameDecoder decoder(opts_.max_frame);
        decoder.feed(initial);
        std::string data;
        for (;;) {
            while (auto frame = decoder.next()) {
                co_await handle_frame(*frame);
                if (closed_ || closing_) co_return;
            }
            if (decoder.failed()) {
                ++server_.counters.bad_frames;
                send(0, make_error(ErrorCode::BadRequest, decoder.error()));
                close_after_flush();
                co_return;
            }
            data.clear();
            if (!co_await read_more(data)) co_return;
            decoder.feed(data);
        }
    }

    awaitable<void> handle_frame(const std::string& frame) {
        ++server_.counters.frames;
        auto envelope = decode_binary(frame);
        if (!envelope) {
            // A peer that sends garbage is broken or hostile: tell it why, then hang up.
            ++server_.counters.bad_frames;
            send(0, make_error(ErrorCode::BadRequest, envelope.error()));
            close_after_flush();
            co_return;
        }
        if (!bucket_.try_take()) {
            ++server_.counters.rate_limited;
            send(envelope->request_id, make_error(ErrorCode::RateLimited, "too many requests: slow down"));
            co_return;
        }
        // Drill: drop this share of connections mid-session, as a flaky
        // network or a load balancer restart would. Clients must reconnect,
        // resume and retry (idempotency keys) without losing a move.
        if (hello_done_ && server_.options.flags) {
            if (const auto pct = server_.options.flags->number("fault.drop_connection_pct"); pct > 0) {
                thread_local std::mt19937 rng{std::random_device{}()};
                if (static_cast<std::int64_t>(rng() % 100) < pct) {
                    server_.instruments.dropped->inc();
                    if (auto* l = server_.options.logger) l->warn("dropping connection (injected fault)", {{"user", user_}});
                    close();
                    co_return;
                }
            }
        }
        if (const auto i = envelope->body.index(); i < server_.instruments.requests.size()) server_.instruments.requests[i]->inc();
        co_await dispatch(*envelope);
    }

    awaitable<void> dispatch(const Envelope& env) {
        const std::uint32_t id = env.request_id;
        const Message& body = env.body;
        GameService& service = server_.service;

        if (!hello_done_) {
            const auto* hello = std::get_if<Hello>(&body);
            if (!hello) {
                send(id, make_error(ErrorCode::BadRequest, "the first message must be hello"));
                close_after_flush();
                co_return;
            }
            // The handshake itself (Hello, Welcome, its Error) is always
            // encoded as v1 (version_ is still 1), so any client can read it.
            const std::uint32_t max = server_.max_version();
            // BEGIN SOLUTION(track12): Version negotiation: accept an offer >= MinProtocolVersion (only exactly `max` without opts_.negotiate_down), answer Welcome{min(offer, max), opts_.name} and speak that version from then on (version_); otherwise UnsupportedVersion and close_after_flush().
            const bool acceptable = opts_.negotiate_down ? hello->version >= MinProtocolVersion : hello->version == max;
            if (!acceptable) {
                send(id, make_error(ErrorCode::UnsupportedVersion,
                                    std::format("this server speaks versions {}..{}, not {}", MinProtocolVersion, max, hello->version)));
                close_after_flush();
                co_return;
            }
            const std::uint32_t agreed = std::min(hello->version, max);
            hello_done_ = true;
            send(id, Welcome{agreed, opts_.name});
            version_ = agreed;
            // STUB if (hello->version != max) {
            // STUB     send(id, make_error(ErrorCode::UnsupportedVersion, "unsupported version"));
            // STUB     close_after_flush();
            // STUB     co_return;
            // STUB }
            // STUB hello_done_ = true;
            // STUB send(id, Welcome{max, opts_.name});
            // END SOLUTION
            co_return;
        }

        if (const auto* m = std::get_if<Ping>(&body)) {
            send(id, Pong{m->nonce});
        } else if (const auto* reg = std::get_if<Register>(&body)) {
            auto r = co_await asio::co_spawn(
                server_.hash_pool, [&]() -> awaitable<Response> { co_return service.register_user(reg->user, reg->password); },
                asio::use_awaitable);
            send(id, std::move(r.reply));
        } else if (const auto* login = std::get_if<Login>(&body)) {
            auto r = co_await asio::co_spawn(
                server_.hash_pool, [&]() -> awaitable<Response> { co_return service.login(login->user, login->password); },
                asio::use_awaitable);
            if (const auto* ok = std::get_if<LoginOk>(&r.reply)) bind_session(ok->user, ok->token);
            send(id, std::move(r.reply));
        } else if (const auto* resume = std::get_if<Resume>(&body)) {
            auto r = service.resume(resume->token);
            if (!r) {
                send(id, make_error(r.error(), "can't resume: log in again"));
            } else {
                bind_session(r->login.user, resume->token);
                send(id, r->login);
                for (auto& game : r->games) send(0, std::move(game));  // where we were
            }
        } else {
            // Everything else needs a live session (checked every time: tokens expire).
            auto user = token_.empty() ? std::expected<std::string, ErrorCode>(std::unexpected(ErrorCode::NotAuthenticated))
                                       : service.authenticate(token_);
            if (!user) {
                send(id, make_error(user.error(), "log in first"));
                co_return;
            }
            Response r;
            if (const auto* c = std::get_if<Challenge>(&body)) {
                r = service.challenge(*user, c->opponent);
            } else if (const auto* mv = std::get_if<Move>(&body)) {
                r = handle_move(*user, *mv);
            } else if (const auto* rs = std::get_if<Resign>(&body)) {
                r = service.resign(*user, rs->game_id);
            } else {
                r.reply = make_error(ErrorCode::BadRequest, std::format("a client can't send '{}'", type_name(body)));
            }
            send(id, std::move(r.reply));
            server_.count_finished(r.notices);
            server_.deliver(r.notices);
        }
    }

    // A move, traced and timed. The span's trace id is the client's
    // (Move.trace_id, protocol v2) when it sent one: the client's logs, ours
    // and the database spans then share one id. No co_await in here: the
    // span sets this thread's trace context.
    Response handle_move(const std::string& user, const Move& mv) {
        const auto t0 = std::chrono::steady_clock::now();
        ops::Tracer* tracer = server_.options.tracer;
        if (tracer && server_.options.flags && !server_.options.flags->enabled("tracing", true)) tracer = nullptr;
        ops::Span span = tracer ? tracer->start("move", mv.trace_id) : ops::Span{};
        std::optional<ops::ScopedContext> context;  // no tracer: still tag the log lines
        if (!span.active() && ops::is_hex_id(mv.trace_id, 32)) context.emplace(ops::TraceContext{mv.trace_id, ops::random_id(8)});
        span.set_attribute("game_id", static_cast<std::int64_t>(mv.game_id));
        span.set_attribute("uci", mv.uci);
        span.set_attribute("user", user);

        Response r = server_.service.submit_move(user, mv);

        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        server_.instruments.move_latency->observe(seconds);
        ops::Logger* logger = server_.options.logger;
        if (const auto* e = std::get_if<Error>(&r.reply)) {
            span.set_error(e->message);
            if (logger) logger->info("move refused", {{"game_id", mv.game_id}, {"uci", mv.uci}, {"user", user}, {"error", e->message}});
        } else {
            server_.instruments.moves->inc();
            if (logger && logger->enabled(ops::Level::Debug)) {
                logger->debug("move", {{"game_id", mv.game_id}, {"uci", mv.uci}, {"user", user}, {"ms", seconds * 1000}});
            }
        }
        return r;
    }

    void bind_session(const std::string& user, const std::string& token) {
        user_ = user;
        token_ = token;
        server_.subscribe_user(user, weak_from_this());
    }

    // --- HTTP and WebSocket ----------------------------------------------------
    awaitable<void> serve_http(std::string data) {
        constexpr std::size_t MaxHead = 16 * 1024;
        for (;;) {
            std::size_t end = 0;
            while ((end = data.find("\r\n\r\n")) == std::string::npos) {
                if (data.size() > MaxHead) {
                    enqueue(http_response(413, "text/plain", "request head too large\n", false));
                    close_after_flush();
                    co_return;
                }
                if (!co_await read_more(data)) co_return;
            }
            auto request = parse_http_request(std::string_view(data).substr(0, end + 4));
            data.erase(0, end + 4);
            ++server_.counters.http_requests;
            if (!request) {
                enqueue(http_response(400, "text/plain", request.error() + "\n", false));
                close_after_flush();
                co_return;
            }
            if (request->is_websocket_upgrade() && request->path().starts_with("/ws/games/")) {
                co_await serve_websocket(*request, std::move(data));
                co_return;
            }
            if (request->method != "GET") {
                enqueue(http_response(405, "text/plain", "only GET is supported\n", false));
                close_after_flush();
                co_return;
            }
            // Every HTTP request runs in a trace context: the caller's
            // (traceparent header) or a new one, so its log lines correlate.
            std::string trace_id = trace_id_from_traceparent(request->header("traceparent").value_or(""));
            if (trace_id.empty()) trace_id = ops::random_id(16);
            const auto [status, type, body] = [&] {
                ops::ScopedContext context({trace_id, ops::random_id(8)});
                return route(*request);
            }();
            const bool keep = request->keep_alive();
            enqueue(http_response(status, type, body, keep));
            if (!keep) {
                close_after_flush();
                co_return;
            }
        }
    }

    std::tuple<int, std::string, std::string> route(const HttpRequest& request) {
        const std::string_view path = request.path();
        GameService& service = server_.service;
        if (path == "/") return {200, "text/html; charset=utf-8", std::string(SpectatorPage)};
        // Track 12: operations endpoints.
        if (path == "/metrics") return {200, std::string(ops::PrometheusContentType), server_.render_metrics()};
        if (path == "/api/ready") {
            const bool ready = server_.is_ready();
            std::string report = server_.options.health ? server_.options.health->report_json()
                                                        : nlohmann::json{{"status", ready ? "ready" : "draining"}}.dump();
            if (server_.draining && server_.options.health && !server_.options.health->draining()) {
                report = nlohmann::json{{"status", "draining"}}.dump();
            }
            return {ready ? 200 : 503, "application/json", std::move(report)};
        }
        if (path == "/api/version") {
            return {200, "application/json",
                    nlohmann::json{{"version", server_.options.version},
                                   {"protocol", {{"min", MinProtocolVersion}, {"max", server_.max_version()}}},
                                   {"metrics", ops::MetricsRegistry::backend()},
                                   {"tracing", ops::Tracer::backend()}}
                        .dump()};
        }
        if (path == "/api/flags") {
            return {200, "application/json", server_.options.flags ? server_.options.flags->to_json() : std::string("{}")};
        }
        if (path == "/api/traces") {
            nlohmann::json out = nlohmann::json::array();
            if (server_.options.spans) {
                for (const auto& sp : server_.options.spans->recent()) {
                    out.push_back({{"name", sp.name},
                                   {"trace_id", sp.trace_id},
                                   {"span_id", sp.span_id},
                                   {"parent_id", sp.parent_id},
                                   {"duration_us", sp.duration.count()},
                                   {"error", sp.error},
                                   {"status", sp.status}});
                }
            }
            return {200, "application/json", out.dump()};
        }
        if (path == "/api/live") {
            nlohmann::json games = nlohmann::json::array();
            for (const auto& g : service.live_games()) games.push_back(to_json(g));
            return {200, "application/json", games.dump()};
        }
        if (path == "/api/games") {
            const int limit = std::clamp(parse_int<int>(request.query("limit").value_or("50")).value_or(50), 1, 500);
            const int offset = std::max(0, parse_int<int>(request.query("offset").value_or("0")).value_or(0));
            auto games = service.history(limit, offset);
            if (!games) return {500, "application/json", nlohmann::json{{"error", games.error()}}.dump()};
            nlohmann::json out = nlohmann::json::array();
            for (const auto& g : *games) out.push_back(to_json(g));
            return {200, "application/json", out.dump()};
        }
        if (path.starts_with("/api/games/")) {
            const auto id = parse_int<storage::GameId>(path.substr(11));
            if (!id) return {400, "application/json", R"({"error":"bad game id"})"};
            auto game = service.archived_game(*id);
            if (!game) return {500, "application/json", nlohmann::json{{"error", game.error()}}.dump()};
            if (!*game) return {404, "application/json", R"({"error":"no such game"})"};
            return {200, "application/json", to_json(**game).dump()};
        }
        return {404, "application/json", R"({"error":"not found"})"};
    }

    awaitable<void> serve_websocket(const HttpRequest& request, std::string leftover) {
        // JSON is versioned too: ?v=2 asks for v2 messages (default v1, what
        // the track 8 page and old clients expect).
        const auto v = parse_int<std::uint32_t>(request.query("v").value_or("1")).value_or(1);
        version_ = std::clamp(v, MinProtocolVersion, server_.max_version());
        const auto game_id = parse_int<GameNo>(request.path().substr(10));
        if (!game_id || !server_.service.game(*game_id)) {
            enqueue(http_response(404, "text/plain", "no such game\n", false));
            close_after_flush();
            co_return;
        }
        enqueue(std::format("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                            "Sec-WebSocket-Accept: {}\r\n\r\n",
                            websocket_accept(*request.header("sec-websocket-key"))));
        mode_ = Mode::WebSocket;
        ++server_.counters.websocket_sessions;
        // Subscribe *before* taking the snapshot: a move made in between then
        // arrives twice (spectators skip plies they have) rather than never.
        server_.subscribe_game(*game_id, weak_from_this());
        if (auto state = server_.service.game(*game_id)) send(0, std::move(*state));
        asio::co_spawn(strand_, ping_loop(shared_from_this()), asio::detached);

        WsDecoder decoder(/*expect_masked=*/true);
        decoder.feed(leftover);
        std::string data;
        for (;;) {
            for (;;) {
                auto frame = decoder.next();
                if (!frame) {
                    enqueue(ws_encode(WsOpcode::Close, "\x03\xEA"));  // 1002: protocol error
                    close_after_flush();
                    co_return;
                }
                if (!*frame) break;
                switch ((*frame)->opcode) {
                case WsOpcode::Ping: enqueue(ws_encode(WsOpcode::Pong, (*frame)->payload)); break;
                case WsOpcode::Close:
                    enqueue(ws_encode(WsOpcode::Close, (*frame)->payload));  // echo, then hang up
                    close_after_flush();
                    co_return;
                default: break;  // pongs and anything a spectator says: ignored (but they count as activity)
                }
            }
            data.clear();
            if (!co_await read_more(data)) co_return;
            decoder.feed(data);
        }
    }

    // Pings a WebSocket client regularly: proves the connection is alive
    // (through NATs and proxies that drop idle connections), and its pongs
    // keep our idle timeout from firing on a quiet spectator.
    static awaitable<void> ping_loop(std::shared_ptr<Connection> self) {
        while (!self->closed_ && !self->closing_) {
            self->ping_timer_.expires_after(self->opts_.websocket_ping_interval);
            auto [ec] = co_await self->ping_timer_.async_wait(use_tuple);
            if (ec || self->closed_) co_return;
            self->enqueue(ws_encode(WsOpcode::Ping, "chess"));
        }
    }

    Impl& server_;
    const ServerOptions& opts_;
    Stream stream_;
    Strand strand_;
    std::deque<std::string> queue_;
    asio::steady_timer wake_;
    asio::steady_timer ping_timer_;
    bool closed_ = false;
    bool closing_ = false;
    bool hello_done_ = false;
    std::atomic<Mode> mode_{Mode::Binary};
    std::atomic<std::uint32_t> version_{MinProtocolVersion};  // negotiated in the Hello
    TokenBucket bucket_;
    std::string user_;
    std::string token_;
};

}  // namespace

awaitable<void> ChessServer::Impl::accept_loop(tcp::acceptor& acceptor, bool secure) {
    for (;;) {
        // Each connection gets its own strand: its handlers never run
        // concurrently, even when several threads run the io_context.
        Strand strand = asio::make_strand(io);
        tcp::socket socket(strand);
        auto [ec] = co_await acceptor.async_accept(socket, use_tuple);
        if (stopped || ec == asio::error::operation_aborted) co_return;
        if (ec) {
            // e.g. too many open files: back off a little instead of spinning.
            log("accept failed: " + ec.message());
            asio::steady_timer pause(io, std::chrono::milliseconds(100));
            co_await pause.async_wait(use_tuple);
            continue;
        }
        ++counters.accepted;
        tune_socket(socket, options.tcp_nodelay, options.keepalive);
        if (options.send_buffer_bytes > 0) {
            std::error_code ignored;
            socket.set_option(asio::socket_base::send_buffer_size(options.send_buffer_bytes), ignored);
        }
        auto connection = secure ? std::make_shared<Connection>(*this, Stream(std::move(socket), *tls), strand)
                                 : std::make_shared<Connection>(*this, Stream(std::move(socket)), strand);
        {
            std::lock_guard lock(registry_mutex);
            subscribe(all_connections, connection);
        }
        asio::co_spawn(strand, Connection::run(std::move(connection)), asio::detached);
    }
}

awaitable<void> ChessServer::Impl::outbox_loop() {
    asio::steady_timer timer(io);
    for (;;) {
        timer.expires_after(options.outbox_interval);
        auto [ec] = co_await timer.async_wait(use_tuple);
        if (ec || stopped) co_return;
        auto n = service.dispatch_outbox(publish);
        if (n) counters.events_published += static_cast<std::uint64_t>(*n);
        else log("outbox: " + n.error());
    }
}

ChessServer::ChessServer(ServerOptions options, GameService& service)
    : impl_(std::make_unique<Impl>(std::move(options), service)) {}

ChessServer::~ChessServer() { stop(); }

std::expected<void, std::string> ChessServer::start() {
    Impl& impl = *impl_;
    std::error_code ec;
    const auto address = asio::ip::make_address(impl.options.bind_address, ec);
    if (ec) return std::unexpected("bad bind address: " + impl.options.bind_address);

    auto listen = [&](std::optional<tcp::acceptor>& acceptor, std::uint16_t port) -> std::expected<std::uint16_t, std::string> {
        acceptor.emplace(impl.io);
        const tcp::endpoint endpoint(address, port);
        acceptor->open(endpoint.protocol(), ec);
        // SO_REUSEADDR: restart the server at once even while old connections
        // sit in TIME_WAIT on this port (see the lab).
        if (!ec) acceptor->set_option(asio::socket_base::reuse_address(true), ec);
        if (!ec) acceptor->bind(endpoint, ec);
        if (!ec) acceptor->listen(asio::socket_base::max_listen_connections, ec);
        if (ec) return std::unexpected(std::format("can't listen on {}:{}: {}", impl.options.bind_address, port, ec.message()));
        return acceptor->local_endpoint().port();
    };

    auto plain = listen(impl.plain_acceptor, impl.options.port);
    if (!plain) return std::unexpected(plain.error());
    impl.plain_port = *plain;
    asio::co_spawn(impl.io, impl.accept_loop(*impl.plain_acceptor, false), asio::detached);

    if (impl.options.tls) {
        auto ctx = make_server_tls(*impl.options.tls);
        if (!ctx) return std::unexpected(ctx.error());
        impl.tls = *ctx;
        auto secure = listen(impl.tls_acceptor, impl.options.tls_port);
        if (!secure) return std::unexpected(secure.error());
        impl.secure_port = *secure;
        asio::co_spawn(impl.io, impl.accept_loop(*impl.tls_acceptor, true), asio::detached);
    }
    asio::co_spawn(impl.io, impl.outbox_loop(), asio::detached);

    for (int i = 0; i < std::max(1, impl.options.threads); ++i) {
        impl.threads.emplace_back([&impl] { impl.io.run(); });
    }
    impl.log(std::format("{} listening on {}:{}{}", impl.options.name, impl.options.bind_address, impl.plain_port,
                         impl.options.tls ? std::format(" (TLS on {})", impl.secure_port) : ""));
    return {};
}

void ChessServer::stop() {
    Impl& impl = *impl_;
    if (impl.stopped.exchange(true)) return;
    if (!impl.threads.empty()) {
        // Close the listeners and every connection on their own strands, let
        // the coroutines unwind for a moment, then stop the loop.
        asio::post(impl.io, [&impl] {
            std::error_code ec;
            if (impl.plain_acceptor) impl.plain_acceptor->close(ec);
            if (impl.tls_acceptor) impl.tls_acceptor->close(ec);
        });
        std::vector<std::shared_ptr<Peer>> connections;
        {
            std::lock_guard lock(impl.registry_mutex);
            for (const auto& w : impl.all_connections) {
                if (auto p = w.lock()) connections.push_back(std::move(p));
            }
        }
        for (auto& p : connections) {
            auto c = std::static_pointer_cast<Connection>(p);
            asio::post(c->strand(), [c] { c->close(); });
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        while (impl.counters.active.load() > 0 && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    impl.io.stop();
    for (auto& t : impl.threads) t.join();
    impl.threads.clear();
    impl.hash_pool.join();
}

DrainReport ChessServer::drain(std::chrono::milliseconds deadline, std::chrono::milliseconds unready_grace) {
    using Clock = std::chrono::steady_clock;
    Impl& impl = *impl_;
    DrainReport report;
    const auto t0 = Clock::now();
    if (impl.draining.exchange(true) || impl.stopped) return report;
    if (impl.options.health) impl.options.health->set_draining(true);  // /api/ready -> 503: the balancer stops sending
    auto* logger = impl.options.logger;
    if (logger) logger->info("draining", {{"deadline_ms", deadline.count()}, {"unready_grace_ms", unready_grace.count()}});
    impl.service.begin_drain();  // new games: ShuttingDown
    report.live_at_start = impl.service.live_game_count();  // before the grace: games may end during it
    // Keep accepting for a moment: the load balancer has to see the 503 on
    // /api/ready before we stop answering, or it routes new players to a
    // closed port. Reconnecting players of running games still get in.
    if (unready_grace.count() > 0) std::this_thread::sleep_for(unready_grace);

    // BEGIN SOLUTION(track12): Graceful drain (new games are already refused). 1) Stop accepting: close both acceptors (post to impl.io). 2) Poll live_game_count() (every ~20 ms) until 0 or t0 + deadline. 3) If games remain: report.deadline_hit, abort_live_games("aborted: server shutdown"), count_finished + deliver the notices, report.aborted. 4) Flush the outbox: dispatch_outbox(impl.publish) until it returns 0 (or fails), adding to report.events_flushed and counters.events_published. 5) flush_and_close() every connection and wait (up to 2 s) for counters.active to reach 0.
    const auto until = t0 + deadline;
    asio::post(impl.io, [&impl] {
        std::error_code ec;
        if (impl.plain_acceptor) impl.plain_acceptor->close(ec);
        if (impl.tls_acceptor) impl.tls_acceptor->close(ec);
    });

    int live = impl.service.live_game_count();
    while (live > 0 && Clock::now() < until) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        live = impl.service.live_game_count();
    }
    report.finished = report.live_at_start - live;  // games that ended on their own
    if (live > 0) {
        report.deadline_hit = true;
        const auto notices = impl.service.abort_live_games("aborted: server shutdown");
        impl.count_finished(notices);
        impl.deliver(notices);
        report.aborted = live;
    }

    for (int round = 0; round < 1000; ++round) {
        const auto n = impl.service.dispatch_outbox(impl.publish);
        if (!n) {
            if (logger) logger->error("outbox flush failed", {{"error", n.error()}});
            break;
        }
        if (*n == 0) break;
        report.events_flushed += *n;
        impl.counters.events_published += static_cast<std::uint64_t>(*n);
    }

    std::vector<std::shared_ptr<Peer>> connections;
    {
        std::lock_guard lock(impl.registry_mutex);
        for (const auto& w : impl.all_connections) {
            if (auto p = w.lock()) connections.push_back(std::move(p));
        }
    }
    for (auto& p : connections) std::static_pointer_cast<Connection>(p)->flush_and_close();
    const auto flush_until = Clock::now() + std::chrono::seconds(2);
    while (impl.counters.active.load() > 0 && Clock::now() < flush_until) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    // STUB // nothing: stop() then drops the games in progress, their players' last messages and the outbox
    // END SOLUTION

    report.took = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0);
    if (logger) {
        logger->info("drained", {{"live_at_start", report.live_at_start},
                                 {"finished", report.finished},
                                 {"aborted", report.aborted},
                                 {"events_flushed", report.events_flushed},
                                 {"deadline_hit", report.deadline_hit},
                                 {"ms", report.took.count()}});
    }
    return report;
}

bool ChessServer::draining() const { return impl_->draining; }

std::string ChessServer::metrics_text() { return impl_->render_metrics(); }

std::uint16_t ChessServer::port() const { return impl_->plain_port; }
std::uint16_t ChessServer::tls_port() const { return impl_->secure_port; }

ServerStats ChessServer::stats() const {
    const Counters& c = impl_->counters;
    return {c.accepted, c.active, c.frames, c.bad_frames, c.rate_limited, c.idle_timeouts,
            c.slow_consumers, c.tls_failures, c.http_requests, c.websocket_sessions, c.events_published};
}

}  // namespace chess::net
