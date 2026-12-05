#pragma once
// The client side of chess_server: a library the CLI (and later the Qt app)
// uses. The network work happens in Asio coroutines on the client's own I/O
// thread; the public functions are blocking with a timeout, so callers don't
// need to know about coroutines.
//
// Resilience, end to end:
// - connect: resolve (with a deadline), try every address, TLS handshake
//   with certificate + host name verification, version handshake;
// - a failed connect is retried with exponential backoff and jitter;
// - a dropped connection is re-established the same way, then the session
//   is *resumed* with the token from LoginOk: the server re-attaches us to
//   our games and sends their current state (no new login, no lost game);
// - move() attaches an idempotency key and retries the *same* key across a
//   reconnect: if the first attempt did reach the server, the retry gets the
//   original answer (MoveOk.duplicate) instead of playing the move twice;
// - an idle connection sends pings, so the server's idle timeout and NAT
//   boxes don't close it.

#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "net/http.hpp"
#include "net/protocol.hpp"
#include "net/resilience.hpp"
#include "net/resolve.hpp"

namespace chess::net {

enum class ClientErrorKind {
    Connect,       // couldn't connect (DNS, refused, TLS verification, version)
    Disconnected,  // the connection broke before the answer came
    Timeout,       // no answer in time
    Server,        // the server answered with an Error (see code)
    Protocol,      // the server sent something we don't understand
};

struct ClientError {
    ClientErrorKind kind = ClientErrorKind::Connect;
    ErrorCode code = ErrorCode::Internal;  // for Server errors
    std::string message;
    bool permanent = false;  // retrying can't help: e.g. the server's certificate was rejected
};

template <typename T>
using ClientResult = std::expected<T, ClientError>;

struct ClientOptions {
    std::string host = "127.0.0.1";
    std::string port;
    std::optional<TlsClientConfig> tls;
    std::string client_name = "chess_client";
    std::chrono::milliseconds connect_timeout{5'000};
    std::chrono::milliseconds request_timeout{5'000};
    std::chrono::milliseconds heartbeat{15'000};  // ping after this much silence
    BackoffOptions backoff;
    int max_connect_attempts = 5;  // per (re)connection, then give up
    bool auto_reconnect = true;
    int move_attempts = 4;         // tries per move() across reconnects
    // Track 12: the newest protocol version to offer. Against an older
    // server the client falls back one version at a time.
    std::uint32_t protocol_version = ProtocolVersion;
};

class ChessClient {
public:
    // Connects (with retries). Fails if every attempt failed.
    static ClientResult<std::unique_ptr<ChessClient>> connect(ClientOptions options);
    ~ChessClient();

    ChessClient(const ChessClient&) = delete;
    ChessClient& operator=(const ChessClient&) = delete;

    ClientResult<void> register_user(const std::string& user, const std::string& password);
    ClientResult<LoginOk> login(const std::string& user, const std::string& password);
    // Challenge `opponent`, or join matchmaking with an empty name. The game
    // starts later, as a GameState event.
    ClientResult<void> challenge(const std::string& opponent = {});
    // Plays a move; `key` defaults to a fresh random idempotency key, and
    // `trace_id` (protocol v2; ignored by v1 servers) to a fresh trace id:
    // the server's span and log lines for this move carry it.
    ClientResult<MoveOk> move(GameNo game, const std::string& uci, std::string key = {}, std::string trace_id = {});
    ClientResult<void> resign(GameNo game);
    ClientResult<Pong> ping(std::uint64_t nonce = 1);
    // Any request; the reply, or the Error as a ClientError.
    ClientResult<Message> request(Message message);

    // Server pushes (GameState, MovePlayed, GameOver, Challenge), in order.
    std::optional<Message> next_event(std::chrono::milliseconds timeout);
    // The first queued event of type T (others stay queued for later).
    template <typename T>
    std::optional<T> wait_for(std::chrono::milliseconds timeout) {
        auto m = take_event([](const Message& e) { return std::holds_alternative<T>(e); }, timeout);
        if (!m) return std::nullopt;
        return std::get<T>(std::move(*m));
    }

    // Breaks the TCP connection abruptly, as a network failure would. With
    // auto_reconnect the client comes back and resumes its session.
    void drop_connection();
    bool connected() const;
    bool wait_connected(std::chrono::milliseconds timeout) const;
    int reconnects() const;
    std::string server_name() const;
    std::uint32_t protocol_version() const;  // agreed with the server (0: never connected)

private:
    std::optional<Message> take_event(const std::function<bool(const Message&)>& match, std::chrono::milliseconds timeout);
    struct Impl;
    explicit ChessClient(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

// A WebSocket spectator of one game: receives GameState, then MovePlayed and
// GameOver as they happen (JSON text frames, decoded here).
class Spectator {
public:
    static ClientResult<std::unique_ptr<Spectator>> connect(const std::string& host, const std::string& port, GameNo game,
                                                            std::chrono::milliseconds timeout = std::chrono::seconds(5));
    ~Spectator();

    std::optional<Message> next_event(std::chrono::milliseconds timeout);
    // Sends a WebSocket ping and waits for the pong; returns its payload.
    ClientResult<std::string> ping(const std::string& payload, std::chrono::milliseconds timeout);

private:
    struct Impl;
    explicit Spectator(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

// One HTTP/1.1 GET (Connection: close), for the REST endpoints.
ClientResult<HttpResponse> http_get(const std::string& host, const std::string& port, const std::string& target,
                                    std::chrono::milliseconds timeout = std::chrono::seconds(5));

std::string_view to_string(ClientErrorKind kind);

}  // namespace chess::net
