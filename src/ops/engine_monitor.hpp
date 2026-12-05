#pragma once
// Owns chess_server's analysis engine (Stockfish, or any IEngine), keeps it
// running, and tells the readiness check whether it is healthy.
//
// - probe(): the health check. Starts the engine if there is none, then asks
//   for a 1-ply search with a deadline. A failure throws the engine away;
//   the next probe starts a new one, so a crashed engine is restarted (and
//   counted: chess_engine_restarts_total). Restarts are rate-limited by
//   an exponential backoff, and more than `crash_loop_restarts` in
//   `crash_loop_window` is reported as a crash loop.
// - analyze(): a search for GET /api/analyze, with a deadline.
// - Fault injection: while the flag `fault.engine_crash_loop` is on, every
//   probe kills the running engine first, as if it crashed on start.

#include <chrono>
#include <deque>
#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

#include "engine/engine.hpp"
#include "ops/flags.hpp"
#include "ops/log.hpp"
#include "ops/metrics.hpp"

namespace chess::ops {

class EngineMonitor {
public:
    using Factory = std::function<std::expected<std::unique_ptr<IEngine>, std::string>()>;
    using Clock = std::chrono::steady_clock;

    struct Options {
        std::chrono::milliseconds probe_timeout{2'000};
        std::chrono::milliseconds backoff_initial{200};
        std::chrono::milliseconds backoff_max{10'000};
        int crash_loop_restarts = 3;
        std::chrono::seconds crash_loop_window{60};
    };

    EngineMonitor(Factory factory, Options options, MetricsRegistry* metrics = nullptr, Logger* logger = nullptr,
                  const FeatureFlags* flags = nullptr);

    std::expected<std::string, std::string> probe();
    std::expected<SearchResult, std::string> analyze(const std::string& fen, std::chrono::milliseconds movetime);

    int restarts() const;
    bool up() const;

private:
    std::expected<SearchResult, std::string> search_locked(const std::string& fen, std::chrono::milliseconds movetime,
                                                           std::chrono::milliseconds timeout);
    void crashed_locked(const std::string& why);
    std::expected<void, std::string> ensure_started_locked();

    Factory factory_;
    Options options_;
    MetricsRegistry* metrics_;
    Logger* logger_;
    const FeatureFlags* flags_;

    mutable std::mutex mutex_;  // one search at a time; protects everything below
    std::unique_ptr<IEngine> engine_;
    int starts_ = 0;
    int restarts_ = 0;
    std::deque<Clock::time_point> recent_restarts_;
    std::chrono::milliseconds backoff_{0};
    Clock::time_point next_start_{};
    std::string last_error_;
};

}  // namespace chess::ops
