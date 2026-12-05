#include "net/asio_util.hpp"

#include <format>
#include <future>

#include "security/tls_config.hpp"

#ifdef __linux__
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#endif

namespace chess::net {

std::string_view to_string(ResolveErrorKind kind) {
    switch (kind) {
    case ResolveErrorKind::HostNotFound: return "host_not_found";
    case ResolveErrorKind::TryAgain: return "try_again";
    case ResolveErrorKind::ServiceNotFound: return "service_not_found";
    case ResolveErrorKind::NoData: return "no_data";
    case ResolveErrorKind::Timeout: return "timeout";
    case ResolveErrorKind::Other: return "other";
    }
    return "other";
}

namespace {
ResolveErrorKind classify(const std::error_code& ec) {
    // getaddrinfo reports "no such host" and "DNS is down, try again" differently:
    // callers retry only the second.
    if (ec == asio::error::host_not_found) return ResolveErrorKind::HostNotFound;
    if (ec == asio::error::host_not_found_try_again) return ResolveErrorKind::TryAgain;
    if (ec == asio::error::service_not_found) return ResolveErrorKind::ServiceNotFound;
    if (ec == asio::error::no_data) return ResolveErrorKind::NoData;
    return ResolveErrorKind::Other;
}

struct PendingResolve {
    explicit PendingResolve(asio::any_io_executor ex) : done(std::move(ex)) {}
    asio::steady_timer done;  // cancelled when the answer arrives: an "event"
    std::optional<std::expected<tcp::resolver::results_type, ResolveError>> result;
};
}  // namespace

awaitable<std::expected<tcp::resolver::results_type, ResolveError>> resolve_async(const std::string& host,
                                                                                  const std::string& service,
                                                                                  std::chrono::milliseconds timeout) {
    // getaddrinfo can't be cancelled: Asio runs it on a helper thread and
    // cancel() only discards the answer when it finally comes. Racing it with
    // `||` would therefore wait for it anyway. So the lookup runs detached,
    // owns its state through a shared_ptr, and we stop *waiting* at the
    // deadline. (Same executor for both: the state needs no lock.)
    auto executor = co_await asio::this_coro::executor;
    auto pending = std::make_shared<PendingResolve>(executor);
    asio::co_spawn(
        executor,
        [pending, host, service]() -> awaitable<void> {
            tcp::resolver resolver(co_await asio::this_coro::executor);
            auto [ec, results] = co_await resolver.async_resolve(host, service, use_tuple);
            if (ec) {
                pending->result = std::unexpected(ResolveError{classify(ec), ec.message()});
            } else {
                pending->result = std::move(results);
            }
            pending->done.cancel();
        },
        asio::detached);
    if (!pending->result) {
        pending->done.expires_after(timeout);
        co_await pending->done.async_wait(use_tuple);
    }
    if (!pending->result) {
        co_return std::unexpected(ResolveError{ResolveErrorKind::Timeout, std::format("no answer for {} within {} ms", host, timeout.count())});
    }
    co_return std::move(*pending->result);
}

std::expected<std::vector<std::string>, ResolveError> resolve(const std::string& host, const std::string& service,
                                                              std::chrono::milliseconds timeout) {
    asio::io_context io;
    auto future = asio::co_spawn(io, resolve_async(host, service, timeout), asio::use_future);
    // Run until *our* answer is in; a lookup that outlived the deadline is
    // abandoned (the io_context's destructor still waits for getaddrinfo).
    while (future.wait_for(std::chrono::seconds(0)) != std::future_status::ready && io.run_one() > 0) {
    }
    auto results = future.get();
    if (!results) return std::unexpected(results.error());
    std::vector<std::string> out;
    for (const auto& entry : *results) {
        const auto ep = entry.endpoint();
        out.push_back(ep.address().is_v6() ? std::format("[{}]:{}", ep.address().to_string(), ep.port())
                                           : std::format("{}:{}", ep.address().to_string(), ep.port()));
    }
    return out;
}

void tune_socket(tcp::socket& socket, bool no_delay, bool keepalive) {
    std::error_code ec;
    socket.set_option(tcp::no_delay(no_delay), ec);
    socket.set_option(asio::socket_base::keep_alive(keepalive), ec);
#ifdef __linux__
    if (keepalive) {
        // Linux defaults to 2 hours of silence before the first probe: far too
        // long to notice a dead peer. Probe after 30 s idle, every 10 s, 3 times.
        const int idle = 30, interval = 10, count = 3;
        ::setsockopt(socket.native_handle(), IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof idle);
        ::setsockopt(socket.native_handle(), IPPROTO_TCP, TCP_KEEPINTVL, &interval, sizeof interval);
        ::setsockopt(socket.native_handle(), IPPROTO_TCP, TCP_KEEPCNT, &count, sizeof count);
    }
#endif
}

namespace {
constexpr auto TlsOptions = asio::ssl::context::default_workarounds | asio::ssl::context::no_sslv2 |
                            asio::ssl::context::no_sslv3 | asio::ssl::context::no_tlsv1 |
                            asio::ssl::context::no_tlsv1_1 | asio::ssl::context::single_dh_use;
}

// Track 11: both contexts go through security::harden_*_context (TLS 1.2+,
// AEAD ciphers only, no compression or renegotiation, key/certificate match
// checked, peer verification on) so the server and every other TLS user in
// ChessCpp share one reviewed configuration.
std::expected<std::shared_ptr<asio::ssl::context>, std::string> make_server_tls(const TlsServerConfig& config) {
    auto ctx = std::make_shared<asio::ssl::context>(asio::ssl::context::tls_server);
    auto hardened = security::harden_server_context(
        ctx->native_handle(), {.cert_pem = config.certificate_chain_pem, .key_pem = config.private_key_pem});
    if (!hardened) return std::unexpected("bad server certificate or key: " + hardened.error());
    return ctx;
}

std::expected<std::shared_ptr<asio::ssl::context>, std::string> make_client_tls(const TlsClientConfig& config) {
    auto ctx = std::make_shared<asio::ssl::context>(asio::ssl::context::tls_client);
    if (!config.verify) {
        std::error_code ec;
        ctx->set_options(TlsOptions, ec);
        ctx->set_verify_mode(asio::ssl::verify_none, ec);
        return ctx;
    }
    auto hardened = security::harden_client_context(ctx->native_handle(), {.ca_pem = config.ca_pem});
    if (!hardened) return std::unexpected("bad CA certificate: " + hardened.error());
    return ctx;
}

void prepare_client_tls(asio::ssl::stream<tcp::socket>& stream, const std::string& server_name, bool verify) {
    if (!verify) {
        // SNI only: tell the server which name we want (one IP may host many sites).
        SSL_set_tlsext_host_name(stream.native_handle(), server_name.c_str());
        return;
    }
    // The CA check alone proves "some CA signed this"; the name check proves
    // "...for the host I meant". expect_peer_host sends SNI and makes OpenSSL
    // check the name (or the IP address) during the handshake.
    if (!security::expect_peer_host(stream.native_handle(), server_name)) {
        stream.set_verify_callback([](bool, asio::ssl::verify_context&) { return false; });  // fail closed
    }
}

}  // namespace chess::net
