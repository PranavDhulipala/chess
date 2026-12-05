#pragma once
// TLS done right, in one place, for every program that speaks TLS (the
// network server of track 8, its clients, the telemetry endpoint if one is
// ever built). Works on a raw OpenSSL SSL_CTX, so it fits Asio too:
//
//   asio::ssl::context ctx(asio::ssl::context::tls_server);
//   chess::security::harden_server_context(ctx.native_handle(), {...});
//
//   asio::ssl::context cctx(asio::ssl::context::tls_client);
//   chess::security::harden_client_context(cctx.native_handle(), {});
//   asio::ssl::stream<tcp::socket> s(io, cctx);
//   chess::security::expect_peer_host(s.native_handle(), "chess.example.org");
//
// What "right" means here:
//   - TLS 1.2 minimum (1.3 preferred); no SSLv3/TLS1.0/1.1, no compression,
//     no renegotiation; TLS 1.2 limited to AEAD + forward-secret suites.
//   - Clients always verify the server: chain (system store or a CA file)
//     *and* host name (SNI + SSL_set1_host). Verification without the host
//     check accepts any valid certificate for any site.
//   - Servers: certificate + key from files (never from the repo: see
//     secrets.hpp), checked to match; optional client certificates (mTLS).
//
// Built only if OpenSSL is found (target chess_tls, CHESSCPP_HAS_TLS).

#include <expected>
#include <string>
#include <string_view>

// OpenSSL's own forward declarations: SSL_CTX is struct ssl_ctx_st.
struct ssl_ctx_st;
struct ssl_st;

namespace chess::security {

struct TlsClientOptions {
    std::string ca_file{};  // PEM bundle to trust; empty: the system's default store
    std::string ca_pem{};   // or the PEM text itself (tests, pinned private CAs)
    bool allow_tls12 = true;  // false: TLS 1.3 only
};

struct TlsServerOptions {
    std::string cert_file{};  // PEM chain, leaf first
    std::string key_file{};   // PEM private key (mode 0600; see read_secret_file)
    std::string cert_pem{};   // or the PEM text itself
    std::string key_pem{};
    std::string client_ca_file{};  // non-empty: require client certificates signed by this CA (mTLS)
    std::string client_ca_pem{};
    bool allow_tls12 = true;
};

std::expected<void, std::string> harden_client_context(ssl_ctx_st* ctx, const TlsClientOptions& options);
std::expected<void, std::string> harden_server_context(ssl_ctx_st* ctx, const TlsServerOptions& options);

// Per connection, before the handshake: send SNI and require that the
// server's certificate is valid for `host` (a DNS name or an IP address).
std::expected<void, std::string> expect_peer_host(ssl_st* ssl, std::string_view host);

// The last OpenSSL errors as text (and clears the queue).
std::string tls_errors();

}  // namespace chess::security
