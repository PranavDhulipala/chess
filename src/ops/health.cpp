#include "ops/health.hpp"

#include <nlohmann/json.hpp>

namespace chess::ops {

HealthMonitor::HealthMonitor(std::vector<HealthCheck> checks, std::chrono::milliseconds interval,
                             std::chrono::milliseconds stale_after)
    : checks_(std::move(checks)), interval_(interval), stale_after_(stale_after) {
    for (const auto& c : checks_) statuses_.push_back({c.name, false, c.critical, "not checked yet", 0, {}});
}

HealthMonitor::~HealthMonitor() { stop(); }

void HealthMonitor::start() {
    if (thread_.joinable()) return;
    thread_ = std::thread([this] {
        std::unique_lock lock(mutex_);
        while (!stopping_) {
            lock.unlock();
            run_once();
            lock.lock();
            wake_.wait_for(lock, interval_, [&] { return stopping_; });
        }
    });
}

void HealthMonitor::stop() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void HealthMonitor::run_once() {
    for (std::size_t i = 0; i < checks_.size(); ++i) {
        const auto t0 = Clock::now();
        std::expected<std::string, std::string> r = std::unexpected("probe threw");
        try {
            r = checks_[i].probe();
        } catch (const std::exception& e) {
            r = std::unexpected(std::string("probe threw: ") + e.what());
        }
        const auto t1 = Clock::now();
        std::lock_guard lock(mutex_);
        auto& s = statuses_[i];
        s.ok = r.has_value();
        s.detail = r ? *r : r.error();
        s.latency_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        s.checked_at = t1;
    }
}

bool HealthMonitor::fresh_and_ok(const CheckStatus& s, Clock::time_point now, std::chrono::milliseconds stale_after) {
    return s.ok && s.checked_at != Clock::time_point{} && now - s.checked_at <= stale_after;
}

bool HealthMonitor::ready(Clock::time_point now) const {
    // BEGIN SOLUTION(track12): Readiness: false while draining; otherwise every *critical* check must be ok and fresh (fresh_and_ok: it ran, and not longer than stale_after_ ago). Non-critical checks never make the server unready.
    if (draining_) return false;
    std::lock_guard lock(mutex_);
    for (const auto& s : statuses_) {
        if (s.critical && !fresh_and_ok(s, now, stale_after_)) return false;
    }
    return true;
    // STUB (void)now;
    // STUB return true;  // always "ready": the load balancer keeps sending traffic to a server whose database is down
    // END SOLUTION
}

std::vector<CheckStatus> HealthMonitor::statuses() const {
    std::lock_guard lock(mutex_);
    return statuses_;
}

std::string HealthMonitor::report_json(Clock::time_point now) const {
    nlohmann::json checks = nlohmann::json::object();
    for (const auto& s : statuses()) {
        const bool never = s.checked_at == Clock::time_point{};
        nlohmann::json c{{"ok", fresh_and_ok(s, now, stale_after_)},
                         {"critical", s.critical},
                         {"detail", s.detail},
                         {"latency_ms", s.latency_ms}};
        if (!never) c["age_ms"] = std::chrono::duration_cast<std::chrono::milliseconds>(now - s.checked_at).count();
        if (s.ok && !never && !fresh_and_ok(s, now, stale_after_)) c["detail"] = "stale: the probe has not finished recently";
        checks[s.name] = std::move(c);
    }
    const char* status = draining_ ? "draining" : ready(now) ? "ready" : "not_ready";
    return nlohmann::json{{"status", status}, {"checks", checks}}.dump();
}

}  // namespace chess::ops
