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
//
// Track 12 (operations):
// - protocol versions: a client's Hello offers its newest version; the server
//   answers with min(offer, max_protocol_version) and speaks that version on
//   the connection (docs/api/ADR-0005), so old and new clients and servers mix;
// - observability: Prometheus metrics (GET /metrics), JSON logs, a tracing
//   span around every move (its trace id comes from Move.trace_id or an HTTP
//   traceparent header, and reaches the database spans and the log lines);
// - health: GET /api/live (the process answers) and GET /api/ready (the
//   HealthMonitor's checks: database, engine; 503 while draining);
// - graceful shutdown: drain() stops accepting, refuses new games, lets the
//   games in progress finish until a deadline, aborts (and stores) the rest,
//   flushes the outbox, and sends everything queued before closing;
// - fault injection for drills: the flag fault.drop_connection_pct.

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
#include "ops/flags.hpp"
#include "ops/health.hpp"
#include "ops/log.hpp"
#include "ops/metrics.hpp"
#include "ops/trace.hpp"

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

    // --- Track 12 ----------------------------------------------------------------
    // The newest protocol version spoken; a client offering more is answered
    // with this one. `negotiate_down = false` restores the v1 server's strict
    // rule (exactly max_protocol_version or UnsupportedVersion): the tests use
    // max 1 + strict to play the part of an old server.
    std::uint32_t max_protocol_version = ProtocolVersion;
    bool negotiate_down = true;
    std::string version = "dev";  // GET /api/version, chess_build_info

    // Each may be null. Without a registry the server keeps its own (so GET
    // /metrics always works); without a monitor /api/ready only reflects
    // draining. The flags are read on every use: changes apply at once.
    ops::MetricsRegistry* metrics = nullptr;
    ops::Logger* logger = nullptr;
    ops::Tracer* tracer = nullptr;
    ops::SpanSink* spans = nullptr;  // GET /api/traces: the recent spans
    const ops::FeatureFlags* flags = nullptr;
    ops::HealthMonitor* health = nullptr;
};

// What drain() did.
struct DrainReport {
    int live_at_start = 0;   // games in progress when the drain began
    int finished = 0;        // ... that ended normally before the deadline
    int aborted = 0;         // ... still running at the deadline: ended "*" and stored
    int events_flushed = 0;  // outbox events published during the drain
    bool deadline_hit = false;
    std::chrono::milliseconds took{0};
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

    // Graceful shutdown, part 1 (call stop() after it): turn unready (/api/ready
    // 503) and refuse new games (ShuttingDown); keep accepting connections
    // for `unready_grace` (so the load balancer notices), then stop
    // accepting, wait up to `deadline` for the games in progress, abort the
    // rest, flush the outbox, and flush every connection's queued messages.
    // Blocks; call it from outside the I/O threads (e.g. the main thread).
    DrainReport drain(std::chrono::milliseconds deadline, std::chrono::milliseconds unready_grace = {});
    bool draining() const;

    // The Prometheus text of GET /metrics (gauges refreshed first).
    std::string metrics_text();

    std::uint16_t port() const;
    std::uint16_t tls_port() const;
    ServerStats stats() const;

    struct Impl;  // public so the connection classes in server.cpp can name it

private:
    std::unique_ptr<Impl> impl_;
};

}  // namespace chess::net
