#pragma once
// Internal to chess_net: the Asio pieces shared by the server, the client and
// discovery. Include this first in a .cpp (it sets up <windows.h> macros).
//
// Stream is a TCP socket, optionally wrapped in TLS, so the server and the
// client have one code path for both. Timeouts are written the track 5 way:
// race the operation against a timer with `||`; the loser is cancelled.

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif

#include <asio/as_tuple.hpp>
#include <asio/co_spawn.hpp>
#include <asio/connect.hpp>
#include <asio/detached.hpp>
#include <asio/experimental/awaitable_operators.hpp>
#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/post.hpp>
#include <asio/ssl.hpp>
#include <asio/steady_timer.hpp>
#include <asio/strand.hpp>
#include <asio/this_coro.hpp>
#include <asio/use_awaitable.hpp>
#include <asio/use_future.hpp>
#include <asio/write.hpp>
#include <chrono>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <tuple>

#include "net/resolve.hpp"

namespace chess::net {

using asio::awaitable;
using asio::ip::tcp;
using namespace asio::experimental::awaitable_operators;  // a || b

// co_await op(..., use_tuple) gives (error_code, results...) instead of throwing.
inline constexpr auto use_tuple = asio::as_tuple(asio::use_awaitable);

using IoResult = std::tuple<std::error_code, std::size_t>;

class Stream {
public:
    explicit Stream(tcp::socket socket) : socket_(std::move(socket)) {}
    Stream(tcp::socket socket, asio::ssl::context& tls)
        : tls_(std::make_unique<asio::ssl::stream<tcp::socket>>(std::move(socket), tls)) {}

    bool is_tls() const { return tls_ != nullptr; }
    asio::ssl::stream<tcp::socket>* tls() { return tls_.get(); }
    tcp::socket& socket() { return tls_ ? tls_->next_layer() : *socket_; }

    awaitable<IoResult> read_some(asio::mutable_buffer buffer) {
        if (tls_) co_return co_await tls_->async_read_some(buffer, use_tuple);
        co_return co_await socket_->async_read_some(buffer, use_tuple);
    }
    // Writes everything (async_write loops over partial writes for us).
    awaitable<IoResult> write(asio::const_buffer buffer) {
        if (tls_) co_return co_await asio::async_write(*tls_, buffer, use_tuple);
        co_return co_await asio::async_write(*socket_, buffer, use_tuple);
    }

    // Abortive close: no TLS close_notify (a peer that cares sees a truncated
    // stream). Graceful TLS shutdown needs a round trip we don't wait for.
    void close() {
        std::error_code ec;
        socket().shutdown(tcp::socket::shutdown_both, ec);
        socket().close(ec);
    }

private:
    std::optional<tcp::socket> socket_;
    std::unique_ptr<asio::ssl::stream<tcp::socket>> tls_;
};

// Reads some bytes, or gives up after `timeout` with asio::error::timed_out.
inline awaitable<IoResult> read_with_timeout(Stream& stream, asio::mutable_buffer buffer,
                                             std::chrono::steady_clock::duration timeout) {
    // BEGIN SOLUTION(track8): Race stream.read_some against a steady_timer with `||`; a timer win means a timeout: return {asio::error::timed_out, 0}.
    asio::steady_timer timer(co_await asio::this_coro::executor, timeout);
    auto result = co_await (stream.read_some(buffer) || timer.async_wait(use_tuple));
    if (result.index() == 1) co_return IoResult{asio::error::timed_out, 0};
    co_return std::get<0>(result);
    // STUB (void)timeout;
    // STUB co_return co_await stream.read_some(buffer);  // no timeout: an idle client holds its connection forever
    // END SOLUTION
}

inline awaitable<IoResult> write_with_timeout(Stream& stream, asio::const_buffer buffer,
                                              std::chrono::steady_clock::duration timeout) {
    asio::steady_timer timer(co_await asio::this_coro::executor, timeout);
    auto result = co_await (stream.write(buffer) || timer.async_wait(use_tuple));
    if (result.index() == 1) co_return IoResult{asio::error::timed_out, 0};
    co_return std::get<0>(result);
}

inline awaitable<std::error_code> handshake_with_timeout(Stream& stream, asio::ssl::stream_base::handshake_type type,
                                                         std::chrono::steady_clock::duration timeout) {
    if (!stream.is_tls()) co_return std::error_code{};
    asio::steady_timer timer(co_await asio::this_coro::executor, timeout);
    auto result = co_await (stream.tls()->async_handshake(type, use_tuple) || timer.async_wait(use_tuple));
    if (result.index() == 1) co_return asio::error::timed_out;
    co_return std::get<0>(std::get<0>(result));
}

// Resolves with a deadline (see resolve.hpp for the error kinds).
awaitable<std::expected<tcp::resolver::results_type, ResolveError>> resolve_async(const std::string& host,
                                                                                  const std::string& service,
                                                                                  std::chrono::milliseconds timeout);

// Socket options every chess connection gets (see course/track08.md):
// TCP_NODELAY (moves are tiny and latency-sensitive: don't let Nagle hold
// them back) and SO_KEEPALIVE (notice a peer that vanished without a FIN).
void tune_socket(tcp::socket& socket, bool no_delay, bool keepalive);

std::expected<std::shared_ptr<asio::ssl::context>, std::string> make_server_tls(const TlsServerConfig& config);
std::expected<std::shared_ptr<asio::ssl::context>, std::string> make_client_tls(const TlsClientConfig& config);
// Hostname check + SNI for one client connection.
void prepare_client_tls(asio::ssl::stream<tcp::socket>& stream, const std::string& server_name, bool verify);

}  // namespace chess::net
