#pragma once
// DNS resolution and TLS settings: the parts of "where do I connect, and how
// do I know it's really them" that the client and server share.
//
// Resolution goes through the OS resolver (getaddrinfo), which Asio runs on a
// background thread because getaddrinfo blocks. What can go wrong, and what
// it looks like here:
//   HostNotFound     the name doesn't exist (NXDOMAIN): a typo, or ".invalid"
//   TryAgain         a temporary failure: no DNS server reachable right now
//   ServiceNotFound  the port given by name ("http") isn't in /etc/services
//   NoData           the name exists but has no address of the asked family
//   Timeout          our own deadline: getaddrinfo can take 5 s * retries
// A name can also resolve to several addresses (IPv6 and IPv4, several
// servers): a client must try them in turn, which asio::async_connect does.

#include <chrono>
#include <cstdint>
#include <expected>
#include <string>
#include <vector>

namespace chess::net {

enum class ResolveErrorKind { HostNotFound, TryAgain, ServiceNotFound, NoData, Timeout, Other };
std::string_view to_string(ResolveErrorKind kind);

struct ResolveError {
    ResolveErrorKind kind = ResolveErrorKind::Other;
    std::string message;  // the OS's text
};

// "host:port" strings ("[::1]:80" for IPv6), in the resolver's order.
std::expected<std::vector<std::string>, ResolveError> resolve(const std::string& host, const std::string& service,
                                                              std::chrono::milliseconds timeout = std::chrono::seconds(5));

// TLS (Asio over OpenSSL). PEM text, not file names, so tests can make
// certificates in memory; the apps read the files.
struct TlsServerConfig {
    std::string certificate_chain_pem;  // the server's certificate, then intermediates
    std::string private_key_pem;
};

struct TlsClientConfig {
    std::string ca_pem;       // trusted CA certificates; empty: the system's trust store
    std::string server_name;  // checked against the certificate (and sent as SNI); default: the host
    bool verify = true;       // false only for experiments: it makes TLS worthless against a MITM
};

}  // namespace chess::net
