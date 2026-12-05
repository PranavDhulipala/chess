#pragma once
// GameRepository on SQLite: one connection, prepared statements reused.
//
// Not thread-safe (one connection = one thread at a time). For several
// threads, give each its own SqliteRepository on the same file, e.g. through
// a ConnectionPool<SqliteRepository> (see connection_pool.hpp); WAL mode lets
// readers run while one writer writes.

#include <memory>
#include <string>
#include <unordered_map>

#include "storage/repository.hpp"
#include "storage/sqlite.hpp"

namespace chess::storage {

class SqliteRepository final : public GameRepository {
public:
    // Opens (or creates) the database and migrates it to the latest schema.
    static Result<std::unique_ptr<SqliteRepository>> open(const std::string& path, OpenOptions options = {});

    Result<GameId> add_game(const GameRecord& game) override;
    Result<std::optional<GameRecord>> get_game(GameId id) override;
    Result<std::vector<GameRecord>> list_games(int limit, int offset = 0) override;
    Result<std::vector<GameId>> find_games_with_position(std::string_view fen) override;

    Result<void> put_analysis(const AnalysisRecord& analysis) override;
    Result<std::optional<AnalysisRecord>> get_analysis(std::string_view fen, int min_depth) override;

    Result<std::vector<OutboxEvent>> pending_events(int limit) override;
    Result<void> mark_dispatched(std::int64_t event_id) override;
    Result<void> record_failed_attempt(std::int64_t event_id) override;

    Result<StorageStats> stats() override;

    // For tools and labs (EXPLAIN QUERY PLAN, ad-hoc queries).
    Database& database() { return db_; }

private:
    explicit SqliteRepository(Database db) : db_(std::move(db)) {}
    // A prepared statement for `sql`, prepared on first use and then reused.
    Result<Statement*> statement(const std::string& sql);

    Database db_;
    std::unordered_map<std::string, Statement> statements_;
};

}  // namespace chess::storage
