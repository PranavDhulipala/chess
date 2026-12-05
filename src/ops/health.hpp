#pragma once
// Liveness vs. readiness.
//
// - Live (GET /api/live): the process works: its event loop answers. If not,
//   restart it. Cheap, no dependencies: a server whose database is down is
//   still *alive*, and restarting it would not help.
// - Ready (GET /api/ready): send it traffic. Every critical dependency (the
//   database, the engine) answered its probe recently, and the server is not
//   draining. A load balancer stops routing to a server that is not ready;
//   nothing restarts it.
//
// Probes run on the monitor's own thread every `interval`, never on the
// request path: /api/ready only reads the last results, so a hung database
// can't hang the readiness endpoint too. A result older than
// `stale_after` counts as a failure: a probe that never returns is a failure.

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <expected>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace chess::ops {

struct HealthCheck {
    std::string name;
    // Returns a short detail on success ("12 games", "stockfish 16"), an error otherwise.
    std::function<std::expected<std::string, std::string>()> probe;
    bool critical = true;  // false: reported, but does not affect readiness
};

struct CheckStatus {
    std::string name;
    bool ok = false;
    bool critical = true;
    std::string detail;
    double latency_ms = 0;
    std::chrono::steady_clock::time_point checked_at{};  // epoch: never ran
};

class HealthMonitor {
public:
    using Clock = std::chrono::steady_clock;
    HealthMonitor(std::vector<HealthCheck> checks, std::chrono::milliseconds interval = std::chrono::seconds(2),
                  std::chrono::milliseconds stale_after = std::chrono::seconds(10));
    ~HealthMonitor();  // stops

    void start();       // probes now, then every interval, on a thread
    void stop();
    void run_once();    // every probe, now, on the calling thread

    void set_draining(bool on) { draining_ = on; }
    bool draining() const { return draining_; }

    // Ready: not draining, and every critical check ok and fresh at `now`.
    bool ready(Clock::time_point now = Clock::now()) const;
    std::vector<CheckStatus> statuses() const;
    // {"status":"ready"|"not_ready"|"draining","checks":{"db":{"ok":true,"detail":"...","latency_ms":1.2,"age_ms":800}}}
    std::string report_json(Clock::time_point now = Clock::now()) const;

private:
    static bool fresh_and_ok(const CheckStatus& s, Clock::time_point now, std::chrono::milliseconds stale_after);

    std::vector<HealthCheck> checks_;
    std::chrono::milliseconds interval_;
    std::chrono::milliseconds stale_after_;
    std::atomic<bool> draining_{false};

    mutable std::mutex mutex_;
    std::vector<CheckStatus> statuses_;
    std::condition_variable wake_;
    bool stopping_ = false;
    std::thread thread_;
};

}  // namespace chess::ops
