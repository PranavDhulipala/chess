#include "ops/instrumented_repository.hpp"

#include <chrono>
#include <format>
#include <random>
#include <thread>

namespace chess::ops {

InstrumentedRepository::InstrumentedRepository(storage::GameRepository& inner, RepositoryInstruments instruments)
    : inner_(inner), in_(instruments) {}

template <typename F>
auto InstrumentedRepository::call(const char* op, F&& f) -> decltype(f()) {
    using Clock = std::chrono::steady_clock;
    Span span = in_.tracer ? in_.tracer->start(std::string("db.") + op) : Span{};
    const auto t0 = Clock::now();

    // Fault injection (behind flags, off by default): see docs/ops/drills.md.
    if (in_.flags) {
        if (const auto ms = in_.flags->number("fault.db_latency_ms"); ms > 0) {
            if (in_.metrics) in_.metrics->counter("chess_faults_injected_total", "Faults injected by the drill flags.", {{"fault", "db_latency"}}).inc();
            std::this_thread::sleep_for(std::chrono::milliseconds(std::min<std::int64_t>(ms, 60'000)));
        }
        if (const auto pct = in_.flags->number("fault.db_error_pct"); pct > 0) {
            thread_local std::mt19937 rng{std::random_device{}()};
            if (static_cast<std::int64_t>(rng() % 100) < pct) {
                if (in_.metrics) in_.metrics->counter("chess_faults_injected_total", "Faults injected by the drill flags.", {{"fault", "db_error"}}).inc();
                if (in_.metrics) in_.metrics->counter("chess_db_errors_total", "Failed database calls.", {{"op", op}}).inc();
                span.set_error("injected database error");
                return std::unexpected(storage::DbError{storage::ErrorCode::Unavailable, "injected fault: database unavailable"});
            }
        }
    }

    auto result = f();
    const double seconds = std::chrono::duration<double>(Clock::now() - t0).count();
    if (in_.metrics) {
        in_.metrics->histogram("chess_db_latency_seconds", "Database call latency.", latency_buckets(), {{"op", op}}).observe(seconds);
        if (!result) in_.metrics->counter("chess_db_errors_total", "Failed database calls.", {{"op", op}}).inc();
    }
    if (!result) span.set_error(result.error().what());
    if (in_.logger && (seconds * 1000 >= in_.slow_ms || !result)) {
        if (!result) in_.logger->warn("db error", {{"op", op}, {"error", result.error().what()}});
        else in_.logger->warn("db slow", {{"op", op}, {"ms", seconds * 1000}});
    }
    return result;
}

storage::Result<storage::GameId> InstrumentedRepository::add_game(const storage::GameRecord& game) {
    return call("add_game", [&] { return inner_.add_game(game); });
}
storage::Result<std::optional<storage::GameRecord>> InstrumentedRepository::get_game(storage::GameId id) {
    return call("get_game", [&] { return inner_.get_game(id); });
}
storage::Result<std::vector<storage::GameRecord>> InstrumentedRepository::list_games(int limit, int offset) {
    return call("list_games", [&] { return inner_.list_games(limit, offset); });
}
storage::Result<std::vector<storage::GameId>> InstrumentedRepository::find_games_with_position(std::string_view fen) {
    return call("find_games_with_position", [&] { return inner_.find_games_with_position(fen); });
}
storage::Result<void> InstrumentedRepository::put_analysis(const storage::AnalysisRecord& analysis) {
    return call("put_analysis", [&] { return inner_.put_analysis(analysis); });
}
storage::Result<std::optional<storage::AnalysisRecord>> InstrumentedRepository::get_analysis(std::string_view fen, int min_depth) {
    return call("get_analysis", [&] { return inner_.get_analysis(fen, min_depth); });
}
storage::Result<std::vector<storage::OutboxEvent>> InstrumentedRepository::pending_events(int limit) {
    return call("pending_events", [&] { return inner_.pending_events(limit); });
}
storage::Result<void> InstrumentedRepository::mark_dispatched(std::int64_t event_id) {
    return call("mark_dispatched", [&] { return inner_.mark_dispatched(event_id); });
}
storage::Result<void> InstrumentedRepository::record_failed_attempt(std::int64_t event_id) {
    return call("record_failed_attempt", [&] { return inner_.record_failed_attempt(event_id); });
}
storage::Result<storage::StorageStats> InstrumentedRepository::stats() {
    return call("stats", [&] { return inner_.stats(); });
}

}  // namespace chess::ops
