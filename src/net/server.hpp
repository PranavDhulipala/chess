#pragma once
// ChessServer: the network front of GameService, on Asio coroutines.
//
//   acceptor ──► one coroutine per connection, on its own strand
//                 │  [TLS handshake, with a deadline]
//                 │  sniff the first bytes:
//                 ├─ "GET ..."  ─► HTTP/1.1: REST (/api/...) or WebSocket upgrade (/ws/games/<id>)
//                 └─ otherwise  ─► the binary protocol (frames + codec.hpp)
//                 reader: read_with_timeout -> FrameDecoder -> rate limit -> GameService
//                 writer: a bounded queue, drained by one writer coroutine
//
// Robustness built in (each with a counter in ServerStats and a test):
// - idle timeout: a connection that sends nothing for idle_timeout is closed;
// - write timeout + bounded send queue: a client that doesn't read (a "slow
//   consumer") can't make the server buffer without limit: it is dropped;
// - max frame size, strict decoding: malformed input closes the connection;
// - per-connection token-bucket rate limit: excess requests get RateLimited;
// - slow password hashing runs on a worker pool, not on the I/O threads.
//
// Persistence: finished games go to the GameRepository through GameService;
// a timer publishes the outbox events ("game.saved") with `on_game_saved`.

#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "net/frame.hpp"
#include "net/game_service.hpp"
#include "net/resolve.hpp"

namespace chess::net {

struct ServerOptions {
    std::string bind_address = "127.0.0.1";  // "0.0.0.0": reachable from other machines (see the lab)
    std::uint16_t port = 0;                  // 0: let the OS pick (see ChessServer::port())
    std::optional<TlsServerConfig> tls;      // if set, a second, TLS-only listener on tls_port
    std::uint16_t tls_port = 0;
    std::string name = "chess_server";
    int threads = 1;

    std::chrono::milliseconds idle_timeout{60'000};
    std::chrono::milliseconds handshake_timeout{10'000};
    std::chrono::milliseconds write_timeout{10'000};
    std::chrono::milliseconds websocket_ping_interval{20'000};
    std::size_t max_frame = DefaultMaxFrame;
    std::size_t max_send_queue = 256;  // messages waiting for a slow client before it is dropped
    int send_buffer_bytes = 0;         // SO_SNDBUF; 0 = the OS default (tests make it tiny)

    double rate_per_second = 50;       // token bucket per connection
    double rate_burst = 100;

    bool tcp_nodelay = true;
    bool keepalive = true;

    std::chrono::milliseconds outbox_interval{1'000};
    storage::Publisher on_game_saved;  // receives outbox events; default: logged
    std::function<void(std::string_view)> log;  // default: silent
};

struct ServerStats {
    std::uint64_t accepted = 0;
    std::uint64_t active = 0;
    std::uint64_t frames = 0;
    std::uint64_t bad_frames = 0;
    std::uint64_t rate_limited = 0;
    std::uint64_t idle_timeouts = 0;
    std::uint64_t slow_consumers = 0;
    std::uint64_t tls_failures = 0;
    std::uint64_t http_requests = 0;
    std::uint64_t websocket_sessions = 0;
    std::uint64_t events_published = 0;
};

class ChessServer {
public:
    ChessServer(ServerOptions options, GameService& service);
    ~ChessServer();  // stops

    ChessServer(const ChessServer&) = delete;
    ChessServer& operator=(const ChessServer&) = delete;

    // Binds, listens and starts the I/O threads.
    std::expected<void, std::string> start();
    void stop();

    std::uint16_t port() const;
    std::uint16_t tls_port() const;
    ServerStats stats() const;

    struct Impl;  // public so the connection classes in server.cpp can name it

private:
    std::unique_ptr<Impl> impl_;
};

}  // namespace chess::net
