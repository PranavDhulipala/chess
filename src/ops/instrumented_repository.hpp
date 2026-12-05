#pragma once
// A GameRepository decorator: the same interface, wrapped around the real
// repository, adding what production needs without touching the storage
// code or the game service:
//
// - metrics: chess_db_latency_seconds{op} (histogram), chess_db_errors_total{op};
// - a tracing span "db.<op>" (a child of the request's span);
// - a log line for every call slower than `slow_ms`;
// - fault injection (incident drills): while the flag `fault.db_latency_ms`
//   is > 0, every call first sleeps that long, like a database on a
//   saturated disk; `fault.db_error_pct` makes that share of calls fail with
//   ErrorCode::Unavailable.
//
// The decorator pattern keeps each concern in one place: GameService knows
// nothing of metrics, SqliteRepository nothing of drills.

#include <memory>

#include "ops/flags.hpp"
#include "ops/log.hpp"
#include "ops/metrics.hpp"
#include "ops/trace.hpp"
#include "storage/repository.hpp"

namespace chess::ops {

struct RepositoryInstruments {
    MetricsRegistry* metrics = nullptr;  // each may be null
    Tracer* tracer = nullptr;
    Logger* logger = nullptr;
    const FeatureFlags* flags = nullptr;
    double slow_ms = 100;
};

class InstrumentedRepository final : public storage::GameRepository {
public:
    InstrumentedRepository(storage::GameRepository& inner, RepositoryInstruments instruments);

    storage::Result<storage::GameId> add_game(const storage::GameRecord& game) override;
    storage::Result<std::optional<storage::GameRecord>> get_game(storage::GameId id) override;
    storage::Result<std::vector<storage::GameRecord>> list_games(int limit, int offset) override;
    storage::Result<std::vector<storage::GameId>> find_games_with_position(std::string_view fen) override;
    storage::Result<void> put_analysis(const storage::AnalysisRecord& analysis) override;
    storage::Result<std::optional<storage::AnalysisRecord>> get_analysis(std::string_view fen, int min_depth) override;
    storage::Result<std::vector<storage::OutboxEvent>> pending_events(int limit) override;
    storage::Result<void> mark_dispatched(std::int64_t event_id) override;
    storage::Result<void> record_failed_attempt(std::int64_t event_id) override;
    storage::Result<storage::StorageStats> stats() override;

private:
    template <typename F>
    auto call(const char* op, F&& f) -> decltype(f());

    storage::GameRepository& inner_;
    RepositoryInstruments in_;
};

}  // namespace chess::ops
