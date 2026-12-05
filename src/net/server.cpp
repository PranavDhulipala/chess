#include "net/asio_util.hpp"  // first (Windows macros)
#include "net/server.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <deque>
#include <format>
#include <mutex>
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

struct Counters {
    std::atomic<std::uint64_t> accepted{0}, active{0}, frames{0}, bad_frames{0}, rate_limited{0}, idle_timeouts{0},
        slow_consumers{0}, tls_failures{0}, http_requests{0}, websocket_sessions{0}, events_published{0};
};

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
    Impl(ServerOptions o, GameService& s) : options(std::move(o)), service(s) {}

    ServerOptions options;
    GameService& service;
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
        std::string bytes = mode_.load() == Mode::WebSocket ? ws_encode(WsOpcode::Text, encode_json(envelope))
                                                             : encode_frame(encode_binary(envelope));
        asio::post(strand_, [self = shared_from_this(), bytes = std::move(bytes)]() mutable { self->enqueue(std::move(bytes)); });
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

    void send(std::uint32_t request_id, Message message) {
        Envelope envelope{request_id, std::move(message)};
        enqueue(mode_.load() == Mode::WebSocket ? ws_encode(WsOpcode::Text, encode_json(envelope))
                                                : encode_frame(encode_binary(envelope)));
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
            } else if (hello->version != ProtocolVersion) {
                send(id, make_error(ErrorCode::UnsupportedVersion,
                                    std::format("this server speaks version {}, not {}", ProtocolVersion, hello->version)));
                close_after_flush();
            } else {
                hello_done_ = true;
                send(id, Welcome{ProtocolVersion, opts_.name});
            }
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
                r = service.submit_move(*user, *mv);
            } else if (const auto* rs = std::get_if<Resign>(&body)) {
                r = service.resign(*user, rs->game_id);
            } else {
                r.reply = make_error(ErrorCode::BadRequest, std::format("a client can't send '{}'", type_name(body)));
            }
            send(id, std::move(r.reply));
            server_.deliver(r.notices);
        }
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
            const auto [status, type, body] = route(*request);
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
    storage::Publisher publish = options.on_game_saved;
    if (!publish) {
        publish = [this](const storage::OutboxEvent& e) {
            log(std::format("outbox: {} #{} {}", e.topic, e.id, e.payload));
            return true;
        };
    }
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

std::uint16_t ChessServer::port() const { return impl_->plain_port; }
std::uint16_t ChessServer::tls_port() const { return impl_->secure_port; }

ServerStats ChessServer::stats() const {
    const Counters& c = impl_->counters;
    return {c.accepted, c.active, c.frames, c.bad_frames, c.rate_limited, c.idle_timeouts,
            c.slow_consumers, c.tls_failures, c.http_requests, c.websocket_sessions, c.events_published};
}

}  // namespace chess::net
