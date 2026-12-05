#pragma once
// Helpers for the track 8 tests: an in-process server on loopback, a raw
// socket client for sending exactly the bytes we want, and test certificates
// generated in memory at test time (nothing secret is committed).

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif

#include <gtest/gtest.h>

#include <asio/connect.hpp>
#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/read.hpp>
#include <asio/write.hpp>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include "net/codec.hpp"
#include "net/frame.hpp"
#include "net/game_service.hpp"
#include "net/server.hpp"
#include "net/client.hpp"
#include "storage/sqlite_repository.hpp"

namespace chess::net::test {

using namespace std::chrono_literals;

// --- Test PKI ----------------------------------------------------------------
// A CA, a server certificate it signed (for "localhost" and 127.0.0.1), and an
// impostor: a self-signed certificate for the same name, as a man in the
// middle would present. EC P-256 keys: fast to generate.

struct KeyAndCert {
    std::string cert_pem;
    std::string key_pem;
};

struct TestPki {
    KeyAndCert ca;
    KeyAndCert server;    // signed by ca
    KeyAndCert impostor;  // self-signed, same names
};

namespace detail {
struct PkeyFree {
    void operator()(EVP_PKEY* p) const { EVP_PKEY_free(p); }
};
struct X509Free {
    void operator()(X509* p) const { X509_free(p); }
};
using Key = std::unique_ptr<EVP_PKEY, PkeyFree>;
using Cert = std::unique_ptr<X509, X509Free>;

inline Key make_key() {
    EVP_PKEY* key = nullptr;
    EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_EC, nullptr);
    EVP_PKEY_keygen_init(ctx);
    EVP_PKEY_CTX_set_ec_paramgen_curve_nid(ctx, NID_X9_62_prime256v1);
    EVP_PKEY_keygen(ctx, &key);
    EVP_PKEY_CTX_free(ctx);
    return Key(key);
}

inline void add_ext(X509* cert, X509* issuer, int nid, const char* value) {
    X509V3_CTX ctx;
    X509V3_set_ctx_nodb(&ctx);
    X509V3_set_ctx(&ctx, issuer, cert, nullptr, nullptr, 0);
    X509_EXTENSION* ext = X509V3_EXT_conf_nid(nullptr, &ctx, nid, value);
    X509_add_ext(cert, ext, -1);
    X509_EXTENSION_free(ext);
}

inline Cert make_cert(EVP_PKEY* key, const char* common_name, X509* issuer, EVP_PKEY* issuer_key, bool is_ca) {
    static long serial = 1;
    Cert cert(X509_new());
    X509* x = cert.get();
    X509_set_version(x, 2);
    ASN1_INTEGER_set(X509_get_serialNumber(x), serial++);
    X509_gmtime_adj(X509_getm_notBefore(x), -3600);
    X509_gmtime_adj(X509_getm_notAfter(x), 24 * 3600);
    X509_set_pubkey(x, key);
    X509_NAME* name = X509_get_subject_name(x);
    X509_NAME_add_entry_by_txt(name, "O", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("ChessCpp tests"), -1, -1, 0);
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>(common_name), -1, -1, 0);
    X509_set_issuer_name(x, issuer ? X509_get_subject_name(issuer) : name);
    X509* signer = issuer ? issuer : x;
    if (is_ca) {
        add_ext(x, signer, NID_basic_constraints, "critical,CA:TRUE");
        add_ext(x, signer, NID_key_usage, "critical,keyCertSign,cRLSign");
    } else {
        add_ext(x, signer, NID_basic_constraints, "critical,CA:FALSE");
        add_ext(x, signer, NID_key_usage, "critical,digitalSignature");
        add_ext(x, signer, NID_ext_key_usage, "serverAuth");
        add_ext(x, signer, NID_subject_alt_name, "DNS:localhost,IP:127.0.0.1");
    }
    X509_sign(x, issuer_key ? issuer_key : key, EVP_sha256());
    return cert;
}

inline std::string to_pem(X509* cert) {
    BIO* bio = BIO_new(BIO_s_mem());
    PEM_write_bio_X509(bio, cert);
    char* data = nullptr;
    const long n = BIO_get_mem_data(bio, &data);
    std::string out(data, static_cast<std::size_t>(n));
    BIO_free(bio);
    return out;
}

inline std::string to_pem(EVP_PKEY* key) {
    BIO* bio = BIO_new(BIO_s_mem());
    PEM_write_bio_PrivateKey(bio, key, nullptr, nullptr, 0, nullptr, nullptr);
    char* data = nullptr;
    const long n = BIO_get_mem_data(bio, &data);
    std::string out(data, static_cast<std::size_t>(n));
    BIO_free(bio);
    return out;
}
}  // namespace detail

inline const TestPki& test_pki() {
    static const TestPki pki = [] {
        using namespace detail;
        TestPki p;
        Key ca_key = make_key();
        Cert ca = make_cert(ca_key.get(), "ChessCpp Test CA", nullptr, nullptr, true);
        Key server_key = make_key();
        Cert server = make_cert(server_key.get(), "localhost", ca.get(), ca_key.get(), false);
        Key impostor_key = make_key();
        Cert impostor = make_cert(impostor_key.get(), "localhost", nullptr, nullptr, false);
        p.ca = {to_pem(ca.get()), to_pem(ca_key.get())};
        p.server = {to_pem(server.get()), to_pem(server_key.get())};
        p.impostor = {to_pem(impostor.get()), to_pem(impostor_key.get())};
        return p;
    }();
    return pki;
}

// --- An in-process server ----------------------------------------------------

struct TestServer {
    explicit TestServer(ServerOptions options = {}, GameService::Options service_options = test_service_options()) {
        auto r = storage::SqliteRepository::open(":memory:");
        if (!r) throw std::runtime_error(r.error().what());
        repo = std::move(*r);
        service = std::make_unique<GameService>(std::move(service_options), repo.get());
        options.bind_address = "127.0.0.1";
        options.port = 0;
        if (options.tls) options.tls_port = 0;
        server = std::make_unique<ChessServer>(std::move(options), *service);
        if (auto started = server->start(); !started) throw std::runtime_error(started.error());
    }

    static GameService::Options test_service_options() {
        GameService::Options o;
        o.pbkdf2_iterations = 1000;  // real hashing, just cheaper
        return o;
    }

    std::string port() const { return std::to_string(server->port()); }

    ClientOptions client_options() const {
        ClientOptions o;
        o.host = "127.0.0.1";
        o.port = port();
        o.backoff = BackoffOptions{std::chrono::milliseconds(20), std::chrono::milliseconds(200), 2.0, 0.5};
        o.request_timeout = std::chrono::seconds(5);
        return o;
    }

    // A connected, logged-in client.
    std::unique_ptr<ChessClient> login(const std::string& user, ClientOptions o) const {
        auto c = ChessClient::connect(std::move(o));
        if (!c) throw std::runtime_error("connect: " + c.error().message);
        (void)(*c)->register_user(user, "password-" + user);
        auto ok = (*c)->login(user, "password-" + user);
        if (!ok) throw std::runtime_error("login: " + ok.error().message);
        return std::move(*c);
    }
    std::unique_ptr<ChessClient> login(const std::string& user) const { return login(user, client_options()); }

    std::unique_ptr<storage::SqliteRepository> repo;
    std::unique_ptr<GameService> service;
    std::unique_ptr<ChessServer> server;
};

// Starts a game between two logged-in clients (white challenges, black
// accepts) and returns its id.
inline GameNo start_game(ChessClient& white, ChessClient& black, const std::string& white_name, const std::string& black_name) {
    EXPECT_TRUE(white.challenge(black_name).has_value());
    EXPECT_TRUE(black.wait_for<Challenge>(5s).has_value());
    EXPECT_TRUE(black.challenge(white_name).has_value());
    auto w = white.wait_for<GameState>(5s);
    auto b = black.wait_for<GameState>(5s);
    if (!w || !b) {
        ADD_FAILURE() << "no GameState";
        return 0;
    }
    EXPECT_EQ(w->game_id, b->game_id);
    EXPECT_EQ(w->white, white_name);
    return w->game_id;
}

// --- A raw TCP client: exactly the bytes we choose, synchronous with timeouts ---

class RawConnection {
public:
    explicit RawConnection(std::uint16_t port, int receive_buffer = 0) : socket_(io_) {
        socket_.open(asio::ip::tcp::v4());
        if (receive_buffer > 0) socket_.set_option(asio::socket_base::receive_buffer_size(receive_buffer));
        socket_.connect({asio::ip::make_address("127.0.0.1"), port});
    }

    std::error_code send_bytes(std::string_view bytes) {
        std::error_code ec;
        asio::write(socket_, asio::buffer(bytes), ec);
        return ec;
    }
    std::error_code send(const Envelope& e) { return send_bytes(encode_frame(encode_binary(e))); }
    std::error_code hello() { return send(Envelope{1, Hello{ProtocolVersion, "raw"}}); }

    // Some bytes, or nullopt on timeout; an empty string means the peer closed.
    std::optional<std::string> read_some(std::chrono::milliseconds timeout) {
        std::array<char, 8192> buffer;
        bool done = false;
        std::error_code result;
        std::size_t n = 0;
        socket_.async_read_some(asio::buffer(buffer), [&](std::error_code ec, std::size_t bytes) {
            done = true;
            result = ec;
            n = bytes;
        });
        io_.restart();
        io_.run_for(timeout);
        if (!done) {
            socket_.cancel();
            io_.restart();
            io_.run();
            return std::nullopt;
        }
        if (result) return std::string();
        return std::string(buffer.data(), n);
    }

    std::optional<Envelope> receive(std::chrono::milliseconds timeout = 5s) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        for (;;) {
            if (auto frame = decoder_.next()) {
                auto env = decode_binary(*frame);
                if (!env) return std::nullopt;
                return *env;
            }
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
            if (left <= 0ms) return std::nullopt;
            auto bytes = read_some(left);
            if (!bytes || bytes->empty()) return std::nullopt;
            decoder_.feed(*bytes);
        }
    }

    // Reads (discarding) until the peer closes; false if it is still open at the deadline.
    bool wait_closed(std::chrono::milliseconds timeout = 5s) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (std::chrono::steady_clock::now() < deadline) {
            auto bytes = read_some(std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()));
            if (!bytes) return false;
            if (bytes->empty()) return true;
            decoder_.feed(*bytes);
        }
        return false;
    }

    FrameDecoder& decoder() { return decoder_; }
    asio::ip::tcp::socket& socket() { return socket_; }

private:
    asio::io_context io_;
    asio::ip::tcp::socket socket_;
    FrameDecoder decoder_;
};

}  // namespace chess::net::test
