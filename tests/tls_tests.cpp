// Track 11 tests: the TLS configuration helpers (chess_tls, needs OpenSSL).
//
// No network: the test makes a private CA and a server certificate in
// memory, and runs client and server handshakes over an in-memory BIO pair.

#include <memory>
#include <string>

#include <gtest/gtest.h>

#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include "security/tls_config.hpp"

using namespace chess::security;

namespace {

struct Free {
    void operator()(EVP_PKEY* p) const { EVP_PKEY_free(p); }
    void operator()(X509* p) const { X509_free(p); }
    void operator()(SSL_CTX* p) const { SSL_CTX_free(p); }
    void operator()(SSL* p) const { SSL_free(p); }
    void operator()(BIO* p) const { BIO_free(p); }
};
template <class T>
using Ptr = std::unique_ptr<T, Free>;

struct KeyAndCert {
    Ptr<EVP_PKEY> key;
    Ptr<X509> cert;
    std::string key_pem() const {
        Ptr<BIO> b(BIO_new(BIO_s_mem()));
        PEM_write_bio_PrivateKey(b.get(), key.get(), nullptr, nullptr, 0, nullptr, nullptr);
        return drain(b.get());
    }
    std::string cert_pem() const {
        Ptr<BIO> b(BIO_new(BIO_s_mem()));
        PEM_write_bio_X509(b.get(), cert.get());
        return drain(b.get());
    }
    static std::string drain(BIO* b) {
        char* data = nullptr;
        const long n = BIO_get_mem_data(b, &data);
        return std::string(data, static_cast<std::size_t>(n));
    }
};

void add_ext(X509* cert, X509* issuer, int nid, const char* value) {
    X509V3_CTX ctx;
    X509V3_set_ctx_nodb(&ctx);
    X509V3_set_ctx(&ctx, issuer, cert, nullptr, nullptr, 0);
    X509_EXTENSION* ext = X509V3_EXT_conf_nid(nullptr, &ctx, nid, value);
    ASSERT_NE(ext, nullptr);
    X509_add_ext(cert, ext, -1);
    X509_EXTENSION_free(ext);
}

// A certificate for `cn`, signed by `issuer` (or self-signed), valid for a day.
KeyAndCert make_cert(const char* cn, const KeyAndCert* issuer, bool is_ca, const char* san) {
    KeyAndCert out;
    out.key.reset(EVP_EC_gen("P-256"));
    out.cert.reset(X509_new());
    X509* c = out.cert.get();
    X509_set_version(c, 2);
    static long serial = 1;
    ASN1_INTEGER_set(X509_get_serialNumber(c), serial++);
    X509_gmtime_adj(X509_getm_notBefore(c), -60);
    X509_gmtime_adj(X509_getm_notAfter(c), 24 * 3600);
    X509_set_pubkey(c, out.key.get());
    X509_NAME* name = X509_get_subject_name(c);
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>(cn), -1, -1, 0);
    X509* issuer_cert = issuer ? issuer->cert.get() : c;
    X509_set_issuer_name(c, X509_get_subject_name(issuer_cert));
    if (is_ca) {
        add_ext(c, issuer_cert, NID_basic_constraints, "critical,CA:TRUE");
        add_ext(c, issuer_cert, NID_key_usage, "critical,keyCertSign,cRLSign");
    } else {
        add_ext(c, issuer_cert, NID_basic_constraints, "critical,CA:FALSE");
        add_ext(c, issuer_cert, NID_ext_key_usage, "serverAuth,clientAuth");
    }
    if (san) add_ext(c, issuer_cert, NID_subject_alt_name, san);
    X509_sign(c, issuer ? issuer->key.get() : out.key.get(), EVP_sha256());
    return out;
}

struct Pki {
    KeyAndCert ca = make_cert("ChessCpp Test CA", nullptr, true, nullptr);
    KeyAndCert server = make_cert("localhost", &ca, false, "DNS:localhost,IP:127.0.0.1");
    KeyAndCert client = make_cert("player-1", &ca, false, nullptr);
    KeyAndCert other_ca = make_cert("Someone Else's CA", nullptr, true, nullptr);
};

Ptr<SSL_CTX> server_ctx(const Pki& pki, bool mtls = false) {
    Ptr<SSL_CTX> ctx(SSL_CTX_new(TLS_server_method()));
    TlsServerOptions o{.cert_pem = pki.server.cert_pem(), .key_pem = pki.server.key_pem()};
    if (mtls) o.client_ca_pem = pki.ca.cert_pem();
    auto ok = harden_server_context(ctx.get(), o);
    EXPECT_TRUE(ok) << (ok ? "" : ok.error());
    return ctx;
}

Ptr<SSL_CTX> client_ctx(const std::string& ca_pem) {
    Ptr<SSL_CTX> ctx(SSL_CTX_new(TLS_client_method()));
    auto ok = harden_client_context(ctx.get(), {.ca_pem = ca_pem});
    EXPECT_TRUE(ok) << (ok ? "" : ok.error());
    return ctx;
}

struct Handshake {
    bool ok = false;
    long verify_result = X509_V_OK;
    std::string version;
};

// Runs both ends of a handshake over a BIO pair until both finish or one fails.
Handshake handshake(SSL_CTX* server, SSL_CTX* client, const char* host) {
    Ptr<SSL> s(SSL_new(server));
    Ptr<SSL> c(SSL_new(client));
    BIO* sb = nullptr;
    BIO* cb = nullptr;
    BIO_new_bio_pair(&sb, 0, &cb, 0);
    SSL_set_bio(s.get(), sb, sb);
    SSL_set_bio(c.get(), cb, cb);
    SSL_set_accept_state(s.get());
    SSL_set_connect_state(c.get());
    if (host) {
        auto ok = expect_peer_host(c.get(), host);
        EXPECT_TRUE(ok) << (ok ? "" : ok.error());
    }
    Handshake h;
    bool s_done = false, c_done = false;
    for (int round = 0; round < 50 && !(s_done && c_done); ++round) {
        for (auto [ssl, done] : {std::pair{c.get(), &c_done}, std::pair{s.get(), &s_done}}) {
            if (*done) continue;
            const int rc = SSL_do_handshake(ssl);
            if (rc == 1) {
                *done = true;
                continue;
            }
            const int err = SSL_get_error(ssl, rc);
            if (err != SSL_ERROR_WANT_READ && err != SSL_ERROR_WANT_WRITE) {
                h.verify_result = SSL_get_verify_result(c.get());
                ERR_clear_error();
                return h;
            }
        }
    }
    h.ok = s_done && c_done;
    h.verify_result = SSL_get_verify_result(c.get());
    h.version = SSL_get_version(c.get());
    return h;
}

}  // namespace

TEST(Tls, ClientContextVerifiesPeersWithModernProtocolsOnly) {
    const Pki pki;
    auto ctx = client_ctx(pki.ca.cert_pem());
    EXPECT_EQ(SSL_CTX_get_verify_mode(ctx.get()), SSL_VERIFY_PEER);
    EXPECT_EQ(SSL_CTX_get_min_proto_version(ctx.get()), TLS1_2_VERSION);
    EXPECT_NE(SSL_CTX_get_options(ctx.get()) & SSL_OP_NO_COMPRESSION, 0u);

    Ptr<SSL_CTX> strict(SSL_CTX_new(TLS_client_method()));
    ASSERT_TRUE(harden_client_context(strict.get(), {.ca_pem = pki.ca.cert_pem(), .allow_tls12 = false}));
    EXPECT_EQ(SSL_CTX_get_min_proto_version(strict.get()), TLS1_3_VERSION);
}

TEST(Tls, HandshakeSucceedsWithTheRightCaAndHost) {
    const Pki pki;
    auto server = server_ctx(pki);
    auto client = client_ctx(pki.ca.cert_pem());
    const auto h = handshake(server.get(), client.get(), "localhost");
    EXPECT_TRUE(h.ok);
    EXPECT_EQ(h.verify_result, X509_V_OK);
    EXPECT_EQ(h.version, "TLSv1.3");
}

TEST(Tls, WrongHostNameIsRejected) {
    const Pki pki;
    auto server = server_ctx(pki);
    auto client = client_ctx(pki.ca.cert_pem());
    const auto h = handshake(server.get(), client.get(), "chess.example.org");
    EXPECT_FALSE(h.ok);
    EXPECT_EQ(h.verify_result, X509_V_ERR_HOSTNAME_MISMATCH);
}

TEST(Tls, IpAddressesAreCheckedAgainstIpSans) {
    const Pki pki;
    auto server = server_ctx(pki);
    auto client = client_ctx(pki.ca.cert_pem());
    EXPECT_TRUE(handshake(server.get(), client.get(), "127.0.0.1").ok);
    const auto wrong = handshake(server.get(), client.get(), "127.0.0.2");
    EXPECT_FALSE(wrong.ok);
    EXPECT_EQ(wrong.verify_result, X509_V_ERR_IP_ADDRESS_MISMATCH);
}

TEST(Tls, CertificateFromAnUntrustedCaIsRejected) {
    const Pki pki;
    auto server = server_ctx(pki);
    auto client = client_ctx(pki.other_ca.cert_pem());
    const auto h = handshake(server.get(), client.get(), "localhost");
    EXPECT_FALSE(h.ok);
    EXPECT_EQ(h.verify_result, X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT_LOCALLY);
}

TEST(Tls, OldProtocolVersionsAreRefused) {
    const Pki pki;
    auto server = server_ctx(pki);
    Ptr<SSL_CTX> old_client(SSL_CTX_new(TLS_client_method()));
    SSL_CTX_set_max_proto_version(old_client.get(), TLS1_1_VERSION);
    SSL_CTX_set_verify(old_client.get(), SSL_VERIFY_NONE, nullptr);
    EXPECT_FALSE(handshake(server.get(), old_client.get(), nullptr).ok);
}

TEST(Tls, MutualTlsRequiresAClientCertificate) {
    const Pki pki;
    auto server = server_ctx(pki, /*mtls=*/true);

    auto anonymous = client_ctx(pki.ca.cert_pem());
    EXPECT_FALSE(handshake(server.get(), anonymous.get(), "localhost").ok);

    auto with_cert = client_ctx(pki.ca.cert_pem());
    ASSERT_EQ(SSL_CTX_use_certificate(with_cert.get(), pki.client.cert.get()), 1);
    ASSERT_EQ(SSL_CTX_use_PrivateKey(with_cert.get(), pki.client.key.get()), 1);
    EXPECT_TRUE(handshake(server.get(), with_cert.get(), "localhost").ok);
}

TEST(Tls, ServerRefusesAKeyThatDoesNotMatchItsCertificate) {
    const Pki pki;
    Ptr<SSL_CTX> ctx(SSL_CTX_new(TLS_server_method()));
    auto r = harden_server_context(ctx.get(), {.cert_pem = pki.server.cert_pem(), .key_pem = pki.client.key_pem()});
    ASSERT_FALSE(r);
    // OpenSSL 3 already refuses in SSL_CTX_use_PrivateKey ("key values
    // mismatch"); older versions only in SSL_CTX_check_private_key.
    EXPECT_TRUE(r.error().find("mismatch") != std::string::npos ||
                r.error().find("does not match") != std::string::npos)
        << r.error();

    Ptr<SSL_CTX> nothing(SSL_CTX_new(TLS_server_method()));
    EXPECT_FALSE(harden_server_context(nothing.get(), {}));
}
