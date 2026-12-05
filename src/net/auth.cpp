#include "net/auth.hpp"

#include <array>
#include <charconv>
#include <format>
#include <stdexcept>
#include <vector>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

namespace chess::net {

namespace {
constexpr std::string_view Scheme = "pbkdf2-sha256";
constexpr std::size_t SaltBytes = 16;
constexpr std::size_t HashBytes = 32;

std::string random_bytes(std::size_t n) {
    std::string out(n, '\0');
    if (RAND_bytes(reinterpret_cast<unsigned char*>(out.data()), static_cast<int>(n)) != 1) {
        throw std::runtime_error("RAND_bytes failed");
    }
    return out;
}

// [[maybe_unused]]: in the starter nothing calls it until you write the TODOs.
[[maybe_unused]] std::string pbkdf2(std::string_view password, std::string_view salt, int iterations) {
    std::string out(HashBytes, '\0');
    if (PKCS5_PBKDF2_HMAC(password.data(), static_cast<int>(password.size()),
                          reinterpret_cast<const unsigned char*>(salt.data()), static_cast<int>(salt.size()), iterations,
                          EVP_sha256(), static_cast<int>(out.size()), reinterpret_cast<unsigned char*>(out.data())) != 1) {
        throw std::runtime_error("PKCS5_PBKDF2_HMAC failed");
    }
    return out;
}
}  // namespace

std::string to_hex(std::string_view bytes) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const char c : bytes) {
        const auto b = static_cast<unsigned char>(c);
        out.push_back(digits[b >> 4]);
        out.push_back(digits[b & 0xF]);
    }
    return out;
}

std::expected<std::string, std::string> from_hex(std::string_view hex) {
    if (hex.size() % 2 != 0) return std::unexpected("odd number of hex digits");
    std::string out;
    out.reserve(hex.size() / 2);
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        unsigned value = 0;
        const auto [ptr, ec] = std::from_chars(hex.data() + i, hex.data() + i + 2, value, 16);
        if (ec != std::errc{} || ptr != hex.data() + i + 2) return std::unexpected("not a hex digit");
        out.push_back(static_cast<char>(value));
    }
    return out;
}

std::string random_hex(std::size_t bytes) { return to_hex(random_bytes(bytes)); }

bool valid_user_name(std::string_view name) {
    if (name.empty() || name.size() > 32) return false;
    for (const char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

std::string hash_password(std::string_view password, int iterations) {
    // BEGIN SOLUTION(track8): Hash with a fresh 16-byte salt: "pbkdf2-sha256$<iterations>$<salt hex>$<hash hex>" (use random_bytes, pbkdf2, to_hex).
    const std::string salt = random_bytes(SaltBytes);
    return std::format("{}${}${}${}", Scheme, iterations, to_hex(salt), to_hex(pbkdf2(password, salt, iterations)));
    // STUB (void)password; (void)iterations;
    // STUB return {};
    // END SOLUTION
}

bool verify_password(std::string_view password, std::string_view encoded) {
    // Split into exactly four '$'-separated parts.
    std::array<std::string_view, 4> parts;
    std::size_t start = 0;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const std::size_t end = i + 1 < parts.size() ? encoded.find('$', start) : encoded.size();
        if (end == std::string_view::npos) return false;
        parts[i] = encoded.substr(start, end - start);
        start = end + 1;
    }
    if (parts[0] != Scheme) return false;
    int iterations = 0;
    const auto [ptr, ec] = std::from_chars(parts[1].data(), parts[1].data() + parts[1].size(), iterations);
    if (ec != std::errc{} || ptr != parts[1].data() + parts[1].size() || iterations < 1) return false;
    const auto salt = from_hex(parts[2]);
    const auto expected = from_hex(parts[3]);
    if (!salt || !expected || expected->size() != HashBytes) return false;

    // BEGIN SOLUTION(track8): Recompute the hash with the stored salt and iterations; compare in constant time (CRYPTO_memcmp).
    const std::string actual = pbkdf2(password, *salt, iterations);
    return CRYPTO_memcmp(actual.data(), expected->data(), HashBytes) == 0;
    // STUB (void)password;
    // STUB return false;
    // END SOLUTION
}

std::string SessionStore::create(const std::string& user) {
    std::string token = random_hex(32);
    std::lock_guard lock(mutex_);
    sessions_[token] = Session{user, now_() + ttl_};
    return token;
}

std::expected<std::string, ErrorCode> SessionStore::check(const std::string& token) {
    std::lock_guard lock(mutex_);
    const auto it = sessions_.find(token);
    if (it == sessions_.end()) return std::unexpected(ErrorCode::NotAuthenticated);
    if (now_() >= it->second.expires) {
        sessions_.erase(it);
        return std::unexpected(ErrorCode::SessionExpired);
    }
    return it->second.user;
}

void SessionStore::revoke(const std::string& token) {
    std::lock_guard lock(mutex_);
    sessions_.erase(token);
}

}  // namespace chess::net
