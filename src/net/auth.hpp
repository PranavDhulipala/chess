#pragma once
// Accounts and sessions: password hashing with a real KDF, session tokens.
//
// Passwords are never stored. We store
//   "pbkdf2-sha256$<iterations>$<salt hex>$<hash hex>"
// where hash = PBKDF2-HMAC-SHA256(password, salt, iterations), computed by
// OpenSSL. Why each part:
// - a *salt* (16 random bytes per account): the same password gives
//   different hashes, so one precomputed table can't crack every account;
// - *many iterations*: each guess costs the attacker ~0.1 s of CPU instead of
//   nanoseconds (a plain SHA-256 is far too fast to be a password hash);
// - the parameters live *in* the string: raise the iteration count later and
//   old hashes still verify (and can be rehashed at the next login);
// - verification compares in *constant time* (CRYPTO_memcmp), so the time a
//   wrong guess takes doesn't reveal how many bytes matched.
//
// Session tokens are 32 random bytes from the OS CSPRNG (RAND_bytes), sent as
// hex. They expire; the server checks the expiry on every request.

#include <chrono>
#include <cstddef>
#include <expected>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

#include "net/protocol.hpp"

namespace chess::net {

// Returns the encoded hash (format above). Throws std::runtime_error if
// OpenSSL fails (out of memory), which callers treat as an internal error.
std::string hash_password(std::string_view password, int iterations = 200'000);
// True if `password` matches `encoded`. False for a malformed `encoded`.
bool verify_password(std::string_view password, std::string_view encoded);

// `bytes` random bytes from a CSPRNG, as lowercase hex (2 * bytes chars).
std::string random_hex(std::size_t bytes);

std::string to_hex(std::string_view bytes);
std::expected<std::string, std::string> from_hex(std::string_view hex);

// Valid user names: 1..32 of [A-Za-z0-9_-].
bool valid_user_name(std::string_view name);

class SessionStore {
public:
    using Clock = std::chrono::steady_clock;
    using Now = std::function<Clock::time_point()>;

    explicit SessionStore(std::chrono::seconds ttl, Now now = [] { return Clock::now(); })
        : ttl_(ttl), now_(std::move(now)) {}

    // A new token for `user`, valid for ttl.
    std::string create(const std::string& user);
    // The user a token belongs to; SessionExpired (and forgotten) if its time
    // is up, NotAuthenticated if it was never issued or was revoked.
    std::expected<std::string, ErrorCode> check(const std::string& token);
    void revoke(const std::string& token);

    std::chrono::seconds ttl() const { return ttl_; }

private:
    struct Session {
        std::string user;
        Clock::time_point expires;
    };
    std::chrono::seconds ttl_;
    Now now_;
    std::mutex mutex_;
    std::unordered_map<std::string, Session> sessions_;
};

}  // namespace chess::net
