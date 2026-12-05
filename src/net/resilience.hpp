#pragma once
// Two small tools for living with an unreliable network:
//
// TokenBucket (server side): rate limiting per client. The bucket holds up
// to `burst` tokens and refills at `rate` tokens per second; each request
// takes one. A client may burst briefly, but its long-run rate is capped. A
// request that finds the bucket empty is refused (Error{RateLimited}), not
// queued: queueing would only move the overload somewhere else.
//
// Backoff (client side): how long to wait before retry number n.
//   cap(n)   = min(max, initial * multiplier^n)
//   delay(n) = uniform(cap(n) * (1 - jitter), cap(n))
// Exponential: a struggling server gets fewer retries, not more. Jitter: a
// thousand clients disconnected by the same outage don't all come back in
// the same millisecond (the "thundering herd"). jitter = 1 is "full jitter",
// the AWS recommendation.
//
// Both take time / randomness as parameters, so tests are deterministic.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <random>

namespace chess::net {

class TokenBucket {
public:
    using Clock = std::chrono::steady_clock;

    TokenBucket(double rate_per_second, double burst, Clock::time_point now = Clock::now())
        : rate_(rate_per_second), burst_(burst), tokens_(burst), last_(now) {}

    // Takes `cost` tokens if there are enough (after refilling for the time
    // since the last call). Returns false, and takes nothing, otherwise.
    bool try_take(Clock::time_point now = Clock::now(), double cost = 1.0) {
        // BEGIN SOLUTION(track8): Refill by elapsed seconds * rate (capped at burst; ignore time going backwards), then take `cost` if available.
        if (now > last_) {
            const double elapsed = std::chrono::duration<double>(now - last_).count();
            tokens_ = std::min(burst_, tokens_ + elapsed * rate_);
            last_ = now;
        }
        if (tokens_ < cost) return false;
        tokens_ -= cost;
        return true;
        // STUB (void)now; (void)cost;
        // STUB return true;
        // END SOLUTION
    }

    double tokens() const { return tokens_; }

private:
    double rate_;
    double burst_;
    double tokens_;
    Clock::time_point last_;
};

struct BackoffOptions {
    std::chrono::milliseconds initial{100};
    std::chrono::milliseconds max{5'000};
    double multiplier = 2.0;
    double jitter = 1.0;  // 0: no randomness; 1: anywhere in [0, cap]
};

class Backoff {
public:
    explicit Backoff(BackoffOptions options = {}, std::uint64_t seed = std::random_device{}())
        : options_(options), rng_(seed) {}

    // The delay before the next attempt; each call counts one attempt.
    std::chrono::milliseconds next() {
        // BEGIN SOLUTION(track8): cap = min(max, initial * multiplier^attempts_); pick uniformly in [cap * (1 - jitter), cap]; count the attempt.
        const double cap = std::min(static_cast<double>(options_.max.count()),
                                    static_cast<double>(options_.initial.count()) * std::pow(options_.multiplier, attempts_));
        const double low = cap * (1.0 - std::clamp(options_.jitter, 0.0, 1.0));
        std::uniform_real_distribution<double> pick(low, cap);
        ++attempts_;
        return std::chrono::milliseconds(static_cast<std::int64_t>(low == cap ? cap : pick(rng_)));
        // STUB ++attempts_;
        // STUB return options_.initial;
        // END SOLUTION
    }

    void reset() { attempts_ = 0; }
    int attempts() const { return attempts_; }

private:
    BackoffOptions options_;
    std::mt19937_64 rng_;
    int attempts_ = 0;
};

}  // namespace chess::net
