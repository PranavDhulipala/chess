#include "security/tls_config.hpp"

#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include <memory>

namespace chess::security {

namespace {

struct BioFree {
    void operator()(BIO* b) const { BIO_free(b); }
};
struct X509Free {
    void operator()(X509* x) const { X509_free(x); }
};
struct PkeyFree {
    void operator()(EVP_PKEY* k) const { EVP_PKEY_free(k); }
};
using BioPtr = std::unique_ptr<BIO, BioFree>;
using X509Ptr = std::unique_ptr<X509, X509Free>;
using PkeyPtr = std::unique_ptr<EVP_PKEY, PkeyFree>;

std::unexpected<std::string> fail(std::string what) {
    const std::string details = tls_errors();
    return std::unexpected(details.empty() ? what : what + ": " + details);
}

BioPtr memory_bio(std::string_view pem) {
    return BioPtr(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())));
}

// Mozilla's "intermediate" TLS 1.2 list: ECDHE (forward secrecy) + AEAD only.
// TLS 1.3 suites are all fine and are configured separately by OpenSSL.
constexpr const char* Tls12Ciphers =
    "ECDHE-ECDSA-AES128-GCM-SHA256:ECDHE-RSA-AES128-GCM-SHA256:"
    "ECDHE-ECDSA-AES256-GCM-SHA384:ECDHE-RSA-AES256-GCM-SHA384:"
    "ECDHE-ECDSA-CHACHA20-POLY1305:ECDHE-RSA-CHACHA20-POLY1305";

std::expected<void, std::string> common_settings(SSL_CTX* ctx, bool allow_tls12) {
    if (!SSL_CTX_set_min_proto_version(ctx, allow_tls12 ? TLS1_2_VERSION : TLS1_3_VERSION))
        return fail("cannot set the minimum TLS version");
    SSL_CTX_set_options(ctx, SSL_OP_NO_COMPRESSION | SSL_OP_NO_RENEGOTIATION);  // CRIME; renegotiation DoS
    if (!SSL_CTX_set_cipher_list(ctx, Tls12Ciphers)) return fail("cannot set the TLS 1.2 ciphers");
    return {};
}

// Adds every certificate in `pem` to the context's trust store.
std::expected<void, std::string> trust_pem(SSL_CTX* ctx, std::string_view pem) {
    auto bio = memory_bio(pem);
    X509_STORE* store = SSL_CTX_get_cert_store(ctx);
    int added = 0;
    while (X509Ptr cert{PEM_read_bio_X509(bio.get(), nullptr, nullptr, nullptr)}) {
        if (!X509_STORE_add_cert(store, cert.get())) return fail("cannot add a CA certificate");
        ++added;
    }
    ERR_clear_error();  // the loop ends with a harmless "no start line"
    if (added == 0) return std::unexpected(std::string("no certificate in the CA PEM text"));
    return {};
}

}  // namespace

std::string tls_errors() {
    std::string out;
    while (const unsigned long e = ERR_get_error()) {
        char buf[256];
        ERR_error_string_n(e, buf, sizeof(buf));
        if (!out.empty()) out += "; ";
        out += buf;
    }
    return out;
}

std::expected<void, std::string> harden_client_context(SSL_CTX* ctx, const TlsClientOptions& options) {
    if (!ctx) return std::unexpected(std::string("no SSL_CTX"));
    // BEGIN SOLUTION(track11): Common settings (TLS 1.2+, AEAD ciphers, no compression/renegotiation), then load the trust anchors (CA PEM, CA file or the system store) and turn on peer verification.
    if (auto ok = common_settings(ctx, options.allow_tls12); !ok) return ok;
    if (!options.ca_pem.empty()) {
        if (auto ok = trust_pem(ctx, options.ca_pem); !ok) return ok;
    } else if (!options.ca_file.empty()) {
        if (!SSL_CTX_load_verify_locations(ctx, options.ca_file.c_str(), nullptr))
            return fail("cannot load CA file " + options.ca_file);
    } else if (!SSL_CTX_set_default_verify_paths(ctx)) {
        return fail("cannot load the system CA store");
    }
    // Without SSL_VERIFY_PEER a client accepts any certificate at all: the
    // handshake "works", and anyone in the middle can read everything.
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, nullptr);
    SSL_CTX_set_verify_depth(ctx, 8);
    // STUB (void)options; (void)&trust_pem; (void)&common_settings;
    // STUB SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, nullptr);  // accepts anything: fix me
    // END SOLUTION
    return {};
}

std::expected<void, std::string> harden_server_context(SSL_CTX* ctx, const TlsServerOptions& options) {
    if (!ctx) return std::unexpected(std::string("no SSL_CTX"));
    if (auto ok = common_settings(ctx, options.allow_tls12); !ok) return ok;

    if (!options.cert_pem.empty()) {
        auto bio = memory_bio(options.cert_pem);
        X509Ptr leaf{PEM_read_bio_X509(bio.get(), nullptr, nullptr, nullptr)};
        if (!leaf || !SSL_CTX_use_certificate(ctx, leaf.get())) return fail("cannot use the server certificate");
        while (X509Ptr extra{PEM_read_bio_X509(bio.get(), nullptr, nullptr, nullptr)}) {
            if (!SSL_CTX_add1_chain_cert(ctx, extra.get())) return fail("cannot add a chain certificate");
        }
        ERR_clear_error();
    } else if (!options.cert_file.empty()) {
        if (!SSL_CTX_use_certificate_chain_file(ctx, options.cert_file.c_str()))
            return fail("cannot load certificate chain " + options.cert_file);
    } else {
        return std::unexpected(std::string("a server needs a certificate"));
    }

    if (!options.key_pem.empty()) {
        auto bio = memory_bio(options.key_pem);
        PkeyPtr key{PEM_read_bio_PrivateKey(bio.get(), nullptr, nullptr, nullptr)};
        if (!key || !SSL_CTX_use_PrivateKey(ctx, key.get())) return fail("cannot use the private key");
    } else if (!options.key_file.empty()) {
        if (!SSL_CTX_use_PrivateKey_file(ctx, options.key_file.c_str(), SSL_FILETYPE_PEM))
            return fail("cannot load private key " + options.key_file);
    } else {
        return std::unexpected(std::string("a server needs a private key"));
    }
    if (!SSL_CTX_check_private_key(ctx)) return fail("the private key does not match the certificate");

    if (!options.client_ca_pem.empty() || !options.client_ca_file.empty()) {
        if (!options.client_ca_pem.empty()) {
            if (auto ok = trust_pem(ctx, options.client_ca_pem); !ok) return ok;
        } else if (!SSL_CTX_load_verify_locations(ctx, options.client_ca_file.c_str(), nullptr)) {
            return fail("cannot load client CA file " + options.client_ca_file);
        }
        SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, nullptr);
    }
    return {};
}

std::expected<void, std::string> expect_peer_host(SSL* ssl, std::string_view host) {
    if (!ssl) return std::unexpected(std::string("no SSL"));
    const std::string h(host);
    // BEGIN SOLUTION(track11): IP literal: check it against the certificate's IP SANs. DNS name: send SNI and require the certificate to match the name (no partial wildcards).
    X509_VERIFY_PARAM* param = SSL_get0_param(ssl);
    X509_VERIFY_PARAM_set_hostflags(param, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
    if (X509_VERIFY_PARAM_set1_ip_asc(param, h.c_str()) == 1) return {};  // an IP address: no SNI
    ERR_clear_error();
    if (!SSL_set_tlsext_host_name(ssl, h.c_str())) return fail("cannot set SNI");
    if (!SSL_set1_host(ssl, h.c_str())) return fail("cannot set the expected host name");
    // STUB (void)ssl;
    // END SOLUTION
    return {};
}

}  // namespace chess::security
