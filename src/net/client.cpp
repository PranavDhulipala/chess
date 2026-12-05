#include "net/asio_util.hpp"  // first (Windows macros)
#include "net/client.hpp"

#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <format>
#include <future>
#include <mutex>
#include <random>
#include <thread>
#include <unordered_map>

#include "net/auth.hpp"
#include "net/codec.hpp"
#include "net/frame.hpp"

namespace chess::net {

std::string_view to_string(ClientErrorKind kind) {
    switch (kind) {
    case ClientErrorKind::Connect: return "connect";
    case ClientErrorKind::Disconnected: return "disconnected";
    case ClientErrorKind::Timeout: return "timeout";
    case ClientErrorKind::Server: return "server";
    case ClientErrorKind::Protocol: return "protocol";
    }
    return "unknown";
}

namespace {
using Clock = std::chrono::steady_clock;

std::unexpected<ClientError> client_error(ClientErrorKind kind, std::string message, ErrorCode code = ErrorCode::Internal) {
    return std::unexpected(ClientError{kind, code, std::move(message)});
}

ClientResult<Message> to_result(Message m) {
    if (const auto* e = std::get_if<Error>(&m)) return client_error(ClientErrorKind::Server, e->message, e->error_code());
    return m;
}

// Resolves and connects, trying every address, with one overall deadline.
awaitable<ClientResult<tcp::socket>> open_tcp(const std::string& host, const std::string& port,
                                              std::chrono::milliseconds timeout) {
    auto executor = co_await asio::this_coro::executor;
    auto endpoints = co_await resolve_async(host, port, timeout);
    if (!endpoints) {
        co_return client_error(ClientErrorKind::Connect,
                               std::format("can't resolve {} ({}): {}", host, to_string(endpoints.error().kind), endpoints.error().message));
    }
    tcp::socket socket(executor);
    asio::steady_timer timer(executor, timeout);
    auto result = co_await (asio::async_connect(socket, *endpoints, use_tuple) || timer.async_wait(use_tuple));
    if (result.index() == 1) co_return client_error(ClientErrorKind::Connect, std::format("connect to {}:{} timed out", host, port));
    if (const auto ec = std::get<0>(std::get<0>(result))) {
        co_return client_error(ClientErrorKind::Connect, std::format("connect to {}:{}: {}", host, port, ec.message()));
    }
    tune_socket(socket, /*no_delay=*/true, /*keepalive=*/true);
    co_return std::move(socket);
}

// A queue of outgoing bytes drained by one writer coroutine (writes must not
// interleave). Single-threaded: used on the client's I/O thread only.
class WriteQueue {
public:
    explicit WriteQueue(asio::any_io_executor executor) : wake_(std::move(executor)) {}
    void push(std::string bytes) {
        queue_.push_back(std::move(bytes));
        wake_.cancel();
    }
    void open() {
        queue_.clear();
        closed_ = false;
    }
    void close() {
        closed_ = true;
        wake_.cancel();
    }
    // Writes until close() or a write error.
    awaitable<void> run(Stream& stream, std::chrono::milliseconds write_timeout) {
        while (!closed_) {
            if (queue_.empty()) {
                wake_.expires_at(asio::steady_timer::time_point::max());
                co_await wake_.async_wait(use_tuple);
                continue;
            }
            const std::string bytes = std::move(queue_.front());
            queue_.pop_front();
            auto [ec, n] = co_await write_with_timeout(stream, asio::buffer(bytes), write_timeout);
            if (ec) co_return;
        }
    }

private:
    asio::steady_timer wake_;
    std::deque<std::string> queue_;
    bool closed_ = false;
};
}  // namespace

// =============================================================================
// ChessClient

struct ChessClient::Impl {
    explicit Impl(ClientOptions o) : options(std::move(o)), backoff(options.backoff) {}

    using Promise = std::promise<ClientResult<Message>>;

    ClientOptions options;
    std::shared_ptr<asio::ssl::context> tls;
    asio::io_context io;  // declared before every I/O object: destroyed last
    std::thread thread;

    // --- I/O thread only -----------------------------------------------------
    std::unique_ptr<Stream> stream;
    FrameDecoder decoder;
    WriteQueue writer{io.get_executor()};
    asio::steady_timer heartbeat_timer{io};
    bool link_up = false;
    std::unordered_map<std::uint32_t, std::shared_ptr<Promise>> pending;
    std::uint32_t next_id = 1;
    std::string token;  // from LoginOk: used to resume after a reconnect
    // Protocol version (track 12): what we offer in Hello (lowered if the
    // server is older, and kept for reconnects) and what was agreed.
    std::uint32_t offered = options.protocol_version;
    std::uint32_t version = MinProtocolVersion;
    Backoff backoff;
    Clock::time_point last_sent{};

    // --- shared with the API threads (under mutex) ---------------------------
    mutable std::mutex mutex;
    mutable std::condition_variable changed;
    std::deque<Message> events;
    bool connected = false;
    bool finished = false;  // gave up for good
    int reconnects = 0;
    std::string server_name;
    std::uint32_t agreed_version = 0;
    std::atomic<bool> stopping{false};

    void push_event(Message m) {
        std::lock_guard lock(mutex);
        events.push_back(std::move(m));
        changed.notify_all();
    }

    void send_frame(std::uint32_t id, Message m) {
        writer.push(encode_frame(encode_binary(Envelope{id, std::move(m)}, version)));
        last_sent = Clock::now();
    }

    void send_request(Message m, std::shared_ptr<Promise> promise) {
        if (!link_up) {
            promise->set_value(client_error(ClientErrorKind::Disconnected, "not connected (reconnecting?)"));
            return;
        }
        const std::uint32_t id = next_id++;
        pending.emplace(id, std::move(promise));
        send_frame(id, std::move(m));
    }

    // A frame from the server: a reply to a pending request, or a push.
    void handle(Envelope env) {
        if (env.request_id == 0) {
            push_event(std::move(env.body));
            return;
        }
        const auto it = pending.find(env.request_id);
        if (it == pending.end()) return;  // a heartbeat's pong, or an answer nobody waits for any more
        if (const auto* ok = std::get_if<LoginOk>(&env.body)) token = ok->token;
        it->second->set_value(to_result(std::move(env.body)));
        pending.erase(it);
    }

    void link_down() {
        if (!link_up) return;
        link_up = false;
        if (stream) stream->close();
        writer.close();
        heartbeat_timer.cancel();
        for (auto& [id, promise] : pending) {
            promise->set_value(client_error(ClientErrorKind::Disconnected, "the connection broke"));
        }
        pending.clear();
        std::lock_guard lock(mutex);
        connected = false;
        changed.notify_all();
    }

    void finish() {
        std::lock_guard lock(mutex);
        finished = true;
        connected = false;
        changed.notify_all();
    }

    // Request/reply before the read loop runs (the handshake).
    awaitable<ClientResult<Message>> exchange(Message m) {
        const std::uint32_t id = next_id++;
        const std::string bytes = encode_frame(encode_binary(Envelope{id, std::move(m)}, version));
        auto [wec, wn] = co_await write_with_timeout(*stream, asio::buffer(bytes), options.connect_timeout);
        if (wec) co_return client_error(ClientErrorKind::Connect, "handshake write: " + wec.message());
        std::array<char, 4096> buffer;
        for (;;) {
            while (auto frame = decoder.next()) {
                auto env = decode_binary(*frame);
                if (!env) co_return client_error(ClientErrorKind::Protocol, env.error());
                if (env->request_id == id) co_return to_result(std::move(env->body));
                handle(std::move(*env));
            }
            if (decoder.failed()) co_return client_error(ClientErrorKind::Protocol, decoder.error());
            auto [ec, n] = co_await read_with_timeout(*stream, asio::buffer(buffer), options.connect_timeout);
            if (ec) co_return client_error(ClientErrorKind::Connect, "handshake read: " + ec.message());
            decoder.feed(std::string_view(buffer.data(), n));
        }
    }

    // One connection attempt: TCP (+TLS), hello, and resume if we have a session.
    awaitable<ClientResult<void>> connect_once() {
        auto socket = co_await open_tcp(options.host, options.port, options.connect_timeout);
        if (!socket) co_return std::unexpected(socket.error());
        if (tls) {
            stream = std::make_unique<Stream>(std::move(*socket), *tls);
            const std::string name = options.tls->server_name.empty() ? options.host : options.tls->server_name;
            prepare_client_tls(*stream->tls(), name, options.tls->verify);
            const auto ec = co_await handshake_with_timeout(*stream, asio::ssl::stream_base::client, options.connect_timeout);
            if (ec) {
                auto failed = client_error(ClientErrorKind::Connect, "TLS handshake failed: " + ec.message());
                // An error from OpenSSL itself (certificate rejected, no shared
                // cipher) will fail the same way next time; a timeout may not.
                failed.error().permanent = ec.category() == asio::error::get_ssl_category();
                co_return failed;
            }
        } else {
            stream = std::make_unique<Stream>(std::move(*socket));
        }
        decoder.reset();

        version = MinProtocolVersion;  // the handshake is always encoded as v1
        auto welcome = co_await exchange(Hello{offered, options.client_name});
        // BEGIN SOLUTION(track12): Version fallback: if the server refused our offer (a Server error with ErrorCode::UnsupportedVersion) and offered > MinProtocolVersion, it is older than us: lower `offered` by one and try again (co_return co_await connect_once()). On Welcome, check its version is in [MinProtocolVersion, offered] (else a Protocol error) and speak it: set `version`.
        if (!welcome && welcome.error().kind == ClientErrorKind::Server && welcome.error().code == ErrorCode::UnsupportedVersion &&
            offered > MinProtocolVersion) {
            --offered;  // the server closes after its error: a new connection, a lower offer
            co_return co_await connect_once();
        }
        if (!welcome) co_return std::unexpected(welcome.error());
        if (const auto* w = std::get_if<Welcome>(&*welcome)) {
            if (w->version < MinProtocolVersion || w->version > offered) {
                co_return client_error(ClientErrorKind::Protocol, std::format("the server chose version {}", w->version));
            }
            version = w->version;
        }
        // STUB if (!welcome) co_return std::unexpected(welcome.error());
        // END SOLUTION
        if (const auto* w = std::get_if<Welcome>(&*welcome)) {
            std::lock_guard lock(mutex);
            server_name = w->server;
            agreed_version = version;
        }
        if (!token.empty()) {
            auto resumed = co_await exchange(Resume{token});
            if (!resumed) {
                if (resumed.error().kind != ClientErrorKind::Server) co_return std::unexpected(resumed.error());
                // Session expired while we were away: connected, but logged out.
                token.clear();
                push_event(make_error(resumed.error().code, "session lost: log in again"));
            }
        }
        co_return ClientResult<void>{};
    }

    awaitable<void> read_loop() {
        std::array<char, 4096> buffer;
        for (;;) {
            while (auto frame = decoder.next()) {
                auto env = decode_binary(*frame);
                if (!env) break;
                handle(std::move(*env));
            }
            if (decoder.failed()) break;
            // Silence for 3 heartbeats (we ping, the server pongs) means the
            // path is dead even if no FIN or RST ever arrived.
            auto [ec, n] = co_await read_with_timeout(*stream, asio::buffer(buffer), 3 * options.heartbeat);
            if (ec) break;
            decoder.feed(std::string_view(buffer.data(), n));
        }
        link_down();
    }

    awaitable<void> write_loop() {
        co_await writer.run(*stream, options.request_timeout);
        link_down();
    }

    awaitable<void> heartbeat_loop() {
        while (link_up) {
            heartbeat_timer.expires_after(options.heartbeat);
            auto [ec] = co_await heartbeat_timer.async_wait(use_tuple);
            if (ec || !link_up) break;
            if (Clock::now() - last_sent >= options.heartbeat) send_frame(next_id++, Ping{0});
        }
    }

    awaitable<void> run(std::shared_ptr<std::promise<ClientResult<void>>> first) {
        bool initial = true;
        for (;;) {
            // BEGIN SOLUTION(track8): Connect with retries: up to options.max_connect_attempts calls of connect_once(), sleeping backoff.next() (a steady_timer) between failures; stop early if `stopping` or the error is `permanent`; backoff.reset() after a success.
            ClientResult<void> result = client_error(ClientErrorKind::Connect, "no attempt made");
            for (int attempt = 1;; ++attempt) {
                result = co_await connect_once();
                if (result || stopping || result.error().permanent || attempt >= options.max_connect_attempts) break;
                asio::steady_timer pause(io, backoff.next());
                co_await pause.async_wait(use_tuple);
            }
            if (result) backoff.reset();
            // STUB ClientResult<void> result = co_await connect_once();  // one try: any hiccup ends the session
            // END SOLUTION
            if (!result) {
                finish();
                if (initial) first->set_value(std::unexpected(result.error()));
                co_return;
            }
            link_up = true;
            writer.open();
            last_sent = Clock::now();
            {
                std::lock_guard lock(mutex);
                connected = true;
                if (!initial) ++reconnects;
                changed.notify_all();
            }
            if (initial) {
                first->set_value({});
                initial = false;
            }
            co_await (read_loop() && write_loop() && heartbeat_loop());
            if (stopping || !options.auto_reconnect) {
                finish();
                co_return;
            }
        }
    }
};

ChessClient::ChessClient(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

ClientResult<std::unique_ptr<ChessClient>> ChessClient::connect(ClientOptions options) {
    auto impl = std::make_unique<Impl>(std::move(options));
    if (impl->options.tls) {
        auto ctx = make_client_tls(*impl->options.tls);
        if (!ctx) return client_error(ClientErrorKind::Connect, ctx.error());
        impl->tls = *ctx;
    }
    std::unique_ptr<ChessClient> client(new ChessClient(std::move(impl)));
    Impl& i = *client->impl_;
    auto first = std::make_shared<std::promise<ClientResult<void>>>();
    auto connected = first->get_future();
    asio::co_spawn(i.io, i.run(first), asio::detached);
    i.thread = std::thread([&i] { i.io.run(); });
    auto result = connected.get();
    if (!result) return std::unexpected(result.error());
    return client;
}

ChessClient::~ChessClient() {
    Impl& impl = *impl_;
    impl.stopping = true;
    asio::post(impl.io, [&impl] { impl.link_down(); });
    // Let the coroutines see the closed link; then stop whatever is left.
    {
        std::unique_lock lock(impl.mutex);
        impl.changed.wait_for(lock, std::chrono::seconds(1), [&] { return impl.finished; });
    }
    impl.io.stop();
    if (impl.thread.joinable()) impl.thread.join();
}

ClientResult<Message> ChessClient::request(Message message) {
    auto promise = std::make_shared<Impl::Promise>();
    auto future = promise->get_future();
    asio::post(impl_->io, [impl = impl_.get(), promise, m = std::move(message)]() mutable {
        impl->send_request(std::move(m), std::move(promise));
    });
    if (future.wait_for(impl_->options.request_timeout) != std::future_status::ready) {
        return client_error(ClientErrorKind::Timeout,
                            std::format("no answer within {} ms", impl_->options.request_timeout.count()));
    }
    return future.get();
}

namespace {
template <typename T>
ClientResult<T> expect(ClientResult<Message> r) {
    if (!r) return std::unexpected(r.error());
    if (auto* v = std::get_if<T>(&*r)) return std::move(*v);
    return client_error(ClientErrorKind::Protocol, std::format("unexpected reply '{}'", type_name(*r)));
}
ClientResult<void> expect_ok(ClientResult<Message> r) {
    auto ok = expect<Ok>(std::move(r));
    if (!ok) return std::unexpected(ok.error());
    return {};
}
}  // namespace

ClientResult<void> ChessClient::register_user(const std::string& user, const std::string& password) {
    return expect_ok(request(Register{user, password}));
}

ClientResult<LoginOk> ChessClient::login(const std::string& user, const std::string& password) {
    return expect<LoginOk>(request(Login{user, password}));
}

ClientResult<void> ChessClient::challenge(const std::string& opponent) { return expect_ok(request(Challenge{opponent})); }

ClientResult<MoveOk> ChessClient::move(GameNo game, const std::string& uci, std::string key, std::string trace_id) {
    if (key.empty()) key = random_hex(8);
    if (trace_id.empty()) trace_id = random_hex(16);  // W3C size: 32 hex digits
    ClientResult<Message> r = client_error(ClientErrorKind::Disconnected, "no attempt made");
    const auto reconnect_wait = impl_->options.connect_timeout * std::max(1, impl_->options.max_connect_attempts);
    for (int attempt = 0; attempt < std::max(1, impl_->options.move_attempts); ++attempt) {
        r = request(Move{game, uci, key, trace_id});
        const bool retryable = !r && (r.error().kind == ClientErrorKind::Disconnected || r.error().kind == ClientErrorKind::Timeout);
        if (!retryable) break;
        // The same key again: if the lost attempt reached the server, this
        // retry gets its answer back instead of playing the move twice.
        if (!wait_connected(reconnect_wait)) break;
    }
    return expect<MoveOk>(std::move(r));
}

ClientResult<void> ChessClient::resign(GameNo game) { return expect_ok(request(Resign{game})); }

ClientResult<Pong> ChessClient::ping(std::uint64_t nonce) { return expect<Pong>(request(Ping{nonce})); }

std::optional<Message> ChessClient::next_event(std::chrono::milliseconds timeout) {
    return take_event([](const Message&) { return true; }, timeout);
}

std::optional<Message> ChessClient::take_event(const std::function<bool(const Message&)>& match,
                                                std::chrono::milliseconds timeout) {
    std::unique_lock lock(impl_->mutex);
    std::optional<Message> found;
    impl_->changed.wait_for(lock, timeout, [&] {
        const auto it = std::ranges::find_if(impl_->events, match);
        if (it == impl_->events.end()) return false;
        found = std::move(*it);
        impl_->events.erase(it);
        return true;
    });
    return found;
}

void ChessClient::drop_connection() {
    asio::post(impl_->io, [impl = impl_.get()] {
        if (impl->stream) impl->stream->close();  // the read loop notices and reconnects
    });
}

bool ChessClient::connected() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->connected;
}

bool ChessClient::wait_connected(std::chrono::milliseconds timeout) const {
    std::unique_lock lock(impl_->mutex);
    return impl_->changed.wait_for(lock, timeout, [&] { return impl_->connected || impl_->finished; }) && impl_->connected;
}

int ChessClient::reconnects() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->reconnects;
}

std::string ChessClient::server_name() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->server_name;
}

std::uint32_t ChessClient::protocol_version() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->agreed_version;
}

// =============================================================================
// Spectator

struct Spectator::Impl {
    asio::io_context io;
    std::thread thread;
    std::unique_ptr<Stream> stream;
    WsDecoder decoder{/*expect_masked=*/false};
    WriteQueue writer{io.get_executor()};
    std::mt19937 rng{std::random_device{}()};

    std::mutex mutex;
    std::condition_variable changed;
    std::deque<Message> events;
    std::deque<std::string> pongs;
    bool closed = false;

    // Clients mask every frame with a fresh random key (RFC 6455 section 5.3).
    void send(WsOpcode op, std::string_view payload) {
        std::array<std::uint8_t, 4> mask{};
        for (auto& b : mask) b = static_cast<std::uint8_t>(rng());
        writer.push(ws_encode(op, payload, mask));
    }

    awaitable<ClientResult<void>> open(std::string host, std::string port, GameNo game, std::chrono::milliseconds timeout) {
        auto socket = co_await open_tcp(host, port, timeout);
        if (!socket) co_return std::unexpected(socket.error());
        stream = std::make_unique<Stream>(std::move(*socket));
        std::string key_bytes(16, '\0');
        for (auto& c : key_bytes) c = static_cast<char>(rng());
        const std::string key = base64_encode(key_bytes);
        const std::string request = std::format(
            "GET /ws/games/{} HTTP/1.1\r\nHost: {}:{}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
            "Sec-WebSocket-Key: {}\r\nSec-WebSocket-Version: 13\r\n\r\n",
            game, host, port, key);
        auto [wec, wn] = co_await write_with_timeout(*stream, asio::buffer(request), timeout);
        if (wec) co_return client_error(ClientErrorKind::Connect, "upgrade request: " + wec.message());
        std::string data;
        std::array<char, 4096> buffer;
        std::size_t end = 0;
        while ((end = data.find("\r\n\r\n")) == std::string::npos) {
            auto [ec, n] = co_await read_with_timeout(*stream, asio::buffer(buffer), timeout);
            if (ec) co_return client_error(ClientErrorKind::Connect, "upgrade response: " + ec.message());
            data.append(buffer.data(), n);
        }
        auto response = parse_http_response(std::string_view(data).substr(0, end + 4));
        if (!response) co_return client_error(ClientErrorKind::Protocol, response.error());
        if (response->status != 101) co_return client_error(ClientErrorKind::Connect, std::format("HTTP {}: not upgraded", response->status));
        bool accepted = false;
        for (const auto& [name, value] : response->headers) {
            if (name == "sec-websocket-accept") accepted = value == websocket_accept(key);
        }
        if (!accepted) co_return client_error(ClientErrorKind::Protocol, "wrong Sec-WebSocket-Accept");
        decoder.feed(std::string_view(data).substr(end + 4));
        co_return ClientResult<void>{};
    }

    awaitable<void> read_loop() {
        std::array<char, 4096> buffer;
        for (;;) {
            for (;;) {
                auto frame = decoder.next();
                if (!frame) {
                    mark_closed();
                    co_return;
                }
                if (!*frame) break;
                switch ((*frame)->opcode) {
                case WsOpcode::Text:
                    if (auto env = decode_json((*frame)->payload)) {
                        std::lock_guard lock(mutex);
                        events.push_back(std::move(env->body));
                        changed.notify_all();
                    }
                    break;
                case WsOpcode::Ping: send(WsOpcode::Pong, (*frame)->payload); break;
                case WsOpcode::Pong: {
                    std::lock_guard lock(mutex);
                    pongs.push_back((*frame)->payload);
                    changed.notify_all();
                    break;
                }
                case WsOpcode::Close: {
                    mark_closed();
                    co_return;
                }
                default: break;
                }
            }
            auto [ec, n] = co_await stream->read_some(asio::buffer(buffer));
            if (ec) {
                    mark_closed();
                    co_return;
                }
            decoder.feed(std::string_view(buffer.data(), n));
        }
    }

    void mark_closed() {
        writer.close();
        if (stream) stream->close();
        std::lock_guard lock(mutex);
        closed = true;
        changed.notify_all();
    }
};

Spectator::Spectator(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

ClientResult<std::unique_ptr<Spectator>> Spectator::connect(const std::string& host, const std::string& port, GameNo game,
                                                            std::chrono::milliseconds timeout) {
    std::unique_ptr<Spectator> s(new Spectator(std::make_unique<Impl>()));
    Impl& impl = *s->impl_;
    auto opened = asio::co_spawn(impl.io, impl.open(host, port, game, timeout), asio::use_future);
    impl.io.run();  // until the handshake is done
    auto result = opened.get();
    if (!result) return std::unexpected(result.error());
    impl.io.restart();
    asio::co_spawn(impl.io, impl.read_loop(), asio::detached);
    asio::co_spawn(impl.io, impl.writer.run(*impl.stream, timeout), asio::detached);
    impl.thread = std::thread([&impl] { impl.io.run(); });
    return s;
}

Spectator::~Spectator() {
    asio::post(impl_->io, [impl = impl_.get()] {
        impl->send(WsOpcode::Close, "\x03\xE8");  // 1000: normal closure
    });
    {
        std::unique_lock lock(impl_->mutex);
        impl_->changed.wait_for(lock, std::chrono::milliseconds(500), [&] { return impl_->closed; });
    }
    impl_->io.stop();
    if (impl_->thread.joinable()) impl_->thread.join();
}

std::optional<Message> Spectator::next_event(std::chrono::milliseconds timeout) {
    std::unique_lock lock(impl_->mutex);
    if (!impl_->changed.wait_for(lock, timeout, [&] { return !impl_->events.empty(); })) return std::nullopt;
    Message m = std::move(impl_->events.front());
    impl_->events.pop_front();
    return m;
}

ClientResult<std::string> Spectator::ping(const std::string& payload, std::chrono::milliseconds timeout) {
    asio::post(impl_->io, [impl = impl_.get(), payload] { impl->send(WsOpcode::Ping, payload); });
    std::unique_lock lock(impl_->mutex);
    if (!impl_->changed.wait_for(lock, timeout, [&] { return !impl_->pongs.empty() || impl_->closed; }) || impl_->pongs.empty()) {
        return client_error(ClientErrorKind::Timeout, "no pong");
    }
    std::string pong = std::move(impl_->pongs.front());
    impl_->pongs.pop_front();
    return pong;
}

// =============================================================================
// http_get

ClientResult<HttpResponse> http_get(const std::string& host, const std::string& port, const std::string& target,
                                    std::chrono::milliseconds timeout) {
    asio::io_context io;
    auto get = [&]() -> awaitable<ClientResult<HttpResponse>> {
        auto socket = co_await open_tcp(host, port, timeout);
        if (!socket) co_return std::unexpected(socket.error());
        Stream stream(std::move(*socket));
        const std::string request =
            std::format("GET {} HTTP/1.1\r\nHost: {}:{}\r\nAccept: application/json\r\nConnection: close\r\n\r\n", target, host, port);
        auto [wec, wn] = co_await write_with_timeout(stream, asio::buffer(request), timeout);
        if (wec) co_return client_error(ClientErrorKind::Disconnected, wec.message());
        std::string data;
        std::array<char, 4096> buffer;
        for (;;) {  // "Connection: close": the body ends when the server closes
            auto [ec, n] = co_await read_with_timeout(stream, asio::buffer(buffer), timeout);
            if (ec == asio::error::eof) break;
            if (ec) co_return client_error(ec == asio::error::timed_out ? ClientErrorKind::Timeout : ClientErrorKind::Disconnected, ec.message());
            data.append(buffer.data(), n);
        }
        auto response = parse_http_response(data);
        if (!response) co_return client_error(ClientErrorKind::Protocol, response.error());
        co_return std::move(*response);
    };
    auto future = asio::co_spawn(io, get(), asio::use_future);
    io.run();
    return future.get();
}

}  // namespace chess::net
