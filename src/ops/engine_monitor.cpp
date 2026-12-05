#include "ops/engine_monitor.hpp"

#include <format>
#include <future>

#include "core/position.hpp"

namespace chess::ops {

namespace {
const std::string StartFen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
}

EngineMonitor::EngineMonitor(Factory factory, Options options, MetricsRegistry* metrics, Logger* logger,
                             const FeatureFlags* flags)
    : factory_(std::move(factory)), options_(options), metrics_(metrics), logger_(logger), flags_(flags) {
    if (metrics_) {
        metrics_->gauge("chess_engine_up", "1 if the analysis engine answered its last probe.").set(0);
        metrics_->counter("chess_engine_restarts_total", "Analysis engine restarts after a failure.");
    }
}

void EngineMonitor::crashed_locked(const std::string& why) {
    engine_.reset();
    last_error_ = why;
    if (metrics_) metrics_->gauge("chess_engine_up", "1 if the analysis engine answered its last probe.").set(0);
    if (logger_) logger_->warn("engine down", {{"error", why}});
    // Back off before the next start: a crashing engine restarted in a tight
    // loop burns CPU and floods the log.
    backoff_ = backoff_.count() == 0 ? options_.backoff_initial : std::min(backoff_ * 2, options_.backoff_max);
    next_start_ = Clock::now() + backoff_;
}

std::expected<void, std::string> EngineMonitor::ensure_started_locked() {
    if (engine_) return {};
    const auto now = Clock::now();
    if (now < next_start_) {
        return std::unexpected(std::format("engine down ({}); next restart in {} ms", last_error_,
                                           std::chrono::duration_cast<std::chrono::milliseconds>(next_start_ - now).count()));
    }
    auto e = factory_();
    if (!e) {
        crashed_locked("start failed: " + e.error());
        return std::unexpected(last_error_);
    }
    engine_ = std::move(*e);
    if (starts_++ > 0) {
        ++restarts_;
        recent_restarts_.push_back(now);
        if (metrics_) metrics_->counter("chess_engine_restarts_total", "Analysis engine restarts after a failure.").inc();
        if (logger_) logger_->info("engine restarted", {{"restarts", restarts_}});
    }
    return {};
}

std::expected<SearchResult, std::string> EngineMonitor::search_locked(const std::string& fen, std::chrono::milliseconds movetime,
                                                                      std::chrono::milliseconds timeout) {
    if (auto ok = ensure_started_locked(); !ok) return std::unexpected(ok.error());
    auto promise = std::make_shared<std::promise<SearchOutcome>>();
    auto future = promise->get_future();
    SearchRequest request;
    request.fen = fen;
    request.movetime = movetime;
    engine_->search_async(std::move(request), [promise](SearchOutcome outcome) { promise->set_value(std::move(outcome)); });
    if (future.wait_for(timeout) != std::future_status::ready) {
        engine_->cancel_pending();
        crashed_locked(std::format("no answer within {} ms", timeout.count()));
        return std::unexpected(last_error_);
    }
    auto outcome = future.get();
    if (!outcome) {
        crashed_locked(outcome.error());
        return std::unexpected(last_error_);
    }
    return std::move(*outcome);
}

std::expected<std::string, std::string> EngineMonitor::probe() {
    std::lock_guard lock(mutex_);
    // Forget restarts that left the window.
    const auto now = Clock::now();
    while (!recent_restarts_.empty() && now - recent_restarts_.front() > options_.crash_loop_window) recent_restarts_.pop_front();

    if (flags_ && flags_->enabled("fault.engine_crash_loop")) {
        // The drill: the engine dies right after every start (a bad binary, a
        // missing library, an OOM kill). Starts still happen, with backoff.
        if (metrics_) metrics_->counter("chess_faults_injected_total", "Faults injected by the drill flags.", {{"fault", "engine_crash"}}).inc();
        const auto started = ensure_started_locked();
        if (engine_) crashed_locked("crashed right after start (injected fault: fault.engine_crash_loop)");
        if (metrics_) metrics_->gauge("chess_engine_up", "1 if the analysis engine answered its last probe.").set(0);
        return std::unexpected(std::format("{}; {} restarts in the last {} s", started ? last_error_ : started.error(),
                                           recent_restarts_.size(), options_.crash_loop_window.count()));
    }

    auto r = search_locked(StartFen, std::chrono::milliseconds(10), options_.probe_timeout);
    const bool looping = static_cast<int>(recent_restarts_.size()) > options_.crash_loop_restarts;
    if (r && !looping) {
        backoff_ = std::chrono::milliseconds(0);
        if (metrics_) metrics_->gauge("chess_engine_up", "1 if the analysis engine answered its last probe.").set(1);
        return std::format("bestmove {} ({} restarts)", r->bestmove, restarts_);
    }
    if (metrics_) metrics_->gauge("chess_engine_up", "1 if the analysis engine answered its last probe.").set(0);
    if (looping) {
        return std::unexpected(std::format("crash loop: {} restarts in the last {} s", recent_restarts_.size(),
                                           options_.crash_loop_window.count()));
    }
    return std::unexpected(r.error());
}

std::expected<SearchResult, std::string> EngineMonitor::analyze(const std::string& fen, std::chrono::milliseconds movetime) {
    if (!Position::from_fen(fen)) return std::unexpected("invalid FEN");
    std::lock_guard lock(mutex_);
    return search_locked(fen, movetime, movetime + options_.probe_timeout);
}

int EngineMonitor::restarts() const {
    std::lock_guard lock(mutex_);
    return restarts_;
}

bool EngineMonitor::up() const {
    std::lock_guard lock(mutex_);
    return engine_ != nullptr;
}

}  // namespace chess::ops
