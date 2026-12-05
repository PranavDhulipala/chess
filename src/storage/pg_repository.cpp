#include "storage/pg_repository.hpp"

#include <array>
#include <format>

#ifdef CHESSCPP_HAS_POSTGRES
#if defined(__GNUC__) && !defined(__clang__)
// GCC 14 at -O2 reports a false "maybe uninitialized" inside std::variant
// when it inlines libpqxx's pqxx::params. Not our code, not a real bug.
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#ifdef CHESSCPP_PQXX_NO_SOURCE_LOCATION
// The installed libpqxx was compiled without std::source_location (see
// CMakeLists.txt). Hide the feature macro while its headers are read, so they
// declare the functions the library actually contains.
#include <version>
#pragma push_macro("__cpp_lib_source_location")
#undef __cpp_lib_source_location
#include <pqxx/pqxx>
#pragma pop_macro("__cpp_lib_source_location")
#else
#include <pqxx/pqxx>
#endif
#endif

namespace chess::storage {

namespace {

constexpr std::array kPostgresMigrations{
    Migration{1, "games and positions",
              R"sql(
CREATE TABLE games (
    id         BIGSERIAL PRIMARY KEY,
    white      TEXT NOT NULL DEFAULT '',
    black      TEXT NOT NULL DEFAULT '',
    result     TEXT NOT NULL DEFAULT '*',
    start_fen  TEXT NOT NULL,
    moves      TEXT NOT NULL DEFAULT '',
    created_at TIMESTAMPTZ NOT NULL DEFAULT now()
);
CREATE TABLE positions (
    game_id BIGINT NOT NULL REFERENCES games(id) ON DELETE CASCADE,
    ply     INTEGER NOT NULL,
    fen     TEXT NOT NULL,
    PRIMARY KEY (game_id, ply)
);
CREATE INDEX positions_by_fen ON positions(fen);
)sql"},
    Migration{2, "analysis cache",
              R"sql(
CREATE TABLE analysis (
    fen        TEXT NOT NULL,
    depth      INTEGER NOT NULL,
    score_cp   INTEGER,
    mate       INTEGER,
    best_move  TEXT NOT NULL,
    pv         TEXT NOT NULL DEFAULT '',
    updated_at TIMESTAMPTZ NOT NULL DEFAULT now(),
    PRIMARY KEY (fen, depth)
);
)sql"},
    Migration{3, "transactional outbox",
              R"sql(
CREATE TABLE outbox (
    id            BIGSERIAL PRIMARY KEY,
    topic         TEXT NOT NULL,
    payload       TEXT NOT NULL,
    created_at    TIMESTAMPTZ NOT NULL DEFAULT now(),
    attempts      INTEGER NOT NULL DEFAULT 0,
    dispatched_at TIMESTAMPTZ
);
CREATE INDEX outbox_pending ON outbox(id) WHERE dispatched_at IS NULL;
)sql"},
    Migration{4, "games.event (additive change: old readers ignore it)",
              R"sql(
ALTER TABLE games ADD COLUMN event TEXT NOT NULL DEFAULT '';
)sql"},
};

}  // namespace

std::span<const Migration> postgres_migrations() { return kPostgresMigrations; }

#ifndef CHESSCPP_HAS_POSTGRES

bool postgres_available() { return false; }

Result<std::unique_ptr<GameRepository>> open_postgres_repository(const std::string&) {
    return fail(ErrorCode::Unavailable, "this build has no PostgreSQL support (libpqxx was not found)");
}

#else

bool postgres_available() { return true; }

namespace {

// libpqxx reports errors with exceptions; at our API boundary they become
// DbError values, like the SQLite backend's.
DbError to_error(const std::exception& e) {
    if (dynamic_cast<const pqxx::integrity_constraint_violation*>(&e)) return {ErrorCode::Constraint, e.what()};
    if (dynamic_cast<const pqxx::broken_connection*>(&e)) return {ErrorCode::Unavailable, e.what()};
    if (dynamic_cast<const pqxx::transaction_rollback*>(&e)) return {ErrorCode::Busy, e.what()};  // retryable
    if (dynamic_cast<const pqxx::insufficient_resources*>(&e)) return {ErrorCode::Io, e.what()};
    if (dynamic_cast<const pqxx::data_exception*>(&e)) return {ErrorCode::InvalidArgument, e.what()};
    return {ErrorCode::Internal, e.what()};
}

// Runs `body` and turns any exception into an error Result.
template <typename F>
auto guarded(F&& body) -> decltype(body()) {
    try {
        return body();
    } catch (const std::exception& e) {
        return std::unexpected(to_error(e));
    }
}

// libpqxx changed its query API between 7.x (Ubuntu 24.04 ships 7.8) and 8.x
// (vcpkg): 7.9 added exec(query, params) and 8 deprecated exec_params. This
// shim picks the right one, so the code below works with both.
template <typename... Args>
pqxx::result exec_with(pqxx::transaction_base& tx, const std::string& sql, Args&&... args) {
#if PQXX_VERSION_MAJOR > 7 || (PQXX_VERSION_MAJOR == 7 && PQXX_VERSION_MINOR >= 9)
    return tx.exec(sql, pqxx::params(std::forward<Args>(args)...));
#else
    return tx.exec_params(sql, std::forward<Args>(args)...);
#endif
}

bool valid_result(std::string_view r) { return r == "1-0" || r == "0-1" || r == "1/2-1/2" || r == "*"; }

constexpr std::string_view kGameColumns =
    "id, white, black, event, result, start_fen, moves, "
    "to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"')";

template <typename Row>
GameRecord read_game(const Row& row) {
    GameRecord g;
    g.id = row[0].template as<std::int64_t>();
    g.white = row[1].template as<std::string>();
    g.black = row[2].template as<std::string>();
    g.event = row[3].template as<std::string>();
    g.result = row[4].template as<std::string>();
    g.start_fen = row[5].template as<std::string>();
    g.moves = split_words(row[6].template as<std::string>());
    g.created_at = row[7].template as<std::string>();
    return g;
}

Result<int> pg_migrate(pqxx::connection& conn, std::span<const Migration> migrations) {
    return guarded([&]() -> Result<int> {
        int applied = 0;
        for (const auto& m : migrations) {
            pqxx::work tx(conn);
            // Serialize migrators: other servers wait here until we commit.
            tx.exec("SELECT pg_advisory_xact_lock(727274)");
            tx.exec(R"sql(
CREATE TABLE IF NOT EXISTS schema_migrations (
    version     INTEGER PRIMARY KEY,
    description TEXT NOT NULL,
    applied_at  TIMESTAMPTZ NOT NULL DEFAULT now()
))sql");
            const auto current = tx.query_value<int>("SELECT coalesce(max(version), 0) FROM schema_migrations");
            if (current > migrations.back().version)
                return fail(ErrorCode::Schema, std::format("database schema version {} is newer than this program", current));
            if (m.version <= current) continue;  // the work is rolled back: nothing to do
            tx.exec(m.sql);
            exec_with(tx, "INSERT INTO schema_migrations(version, description) VALUES ($1, $2)", m.version,
                      std::string(m.description));
            tx.commit();
            ++applied;
        }
        return applied;
    });
}

class PostgresRepository final : public GameRepository {
public:
    explicit PostgresRepository(const std::string& url) : conn_(url) {}

    Result<int> migrate() { return pg_migrate(conn_, postgres_migrations()); }

    Result<GameId> add_game(const GameRecord& game) override {
        if (!valid_result(game.result))
            return fail(ErrorCode::InvalidArgument, std::format("bad result '{}'", game.result));
        auto fens = game_fens(game);
        if (!fens) return std::unexpected(fens.error());
        return guarded([&]() -> Result<GameId> {
            pqxx::work tx(conn_);  // rolled back by its destructor unless committed
            const auto inserted = exec_with(tx,
                                            "INSERT INTO games(white, black, event, result, start_fen, moves) "
                                            "VALUES ($1, $2, $3, $4, $5, $6) RETURNING id",
                                            game.white, game.black, game.event, game.result, game.start_fen,
                                            join_words(game.moves));
            const auto id = inserted[0][0].as<std::int64_t>();
            for (std::size_t ply = 0; ply < fens->size(); ++ply) {
                exec_with(tx, "INSERT INTO positions(game_id, ply, fen) VALUES ($1, $2, $3)", id, static_cast<int>(ply),
                          position_key((*fens)[ply]));
            }
            const auto payload =
                std::format(R"({{"game_id":{},"result":"{}","plies":{}}})", id, game.result, game.moves.size());
            exec_with(tx, "INSERT INTO outbox(topic, payload) VALUES ($1, $2)", std::string("game.saved"), payload);
            tx.commit();
            return id;
        });
    }

    Result<std::optional<GameRecord>> get_game(GameId id) override {
        return guarded([&]() -> Result<std::optional<GameRecord>> {
            pqxx::read_transaction tx(conn_);
            const auto rows = exec_with(tx, std::format("SELECT {} FROM games WHERE id = $1", kGameColumns), id);
            if (rows.empty()) return std::optional<GameRecord>{};
            return std::optional<GameRecord>{read_game(rows[0])};
        });
    }

    Result<std::vector<GameRecord>> list_games(int limit, int offset) override {
        return guarded([&]() -> Result<std::vector<GameRecord>> {
            pqxx::read_transaction tx(conn_);
            const auto rows = exec_with(tx, std::format("SELECT {} FROM games ORDER BY id DESC LIMIT $1 OFFSET $2", kGameColumns),
                                        limit, offset);
            std::vector<GameRecord> games;
            for (const auto& row : rows) games.push_back(read_game(row));
            return games;
        });
    }

    Result<std::vector<GameId>> find_games_with_position(std::string_view fen) override {
        return guarded([&]() -> Result<std::vector<GameId>> {
            pqxx::read_transaction tx(conn_);
            const auto rows = exec_with(tx, "SELECT DISTINCT game_id FROM positions WHERE fen = $1 ORDER BY game_id",
                                        position_key(fen));
            std::vector<GameId> ids;
            for (const auto& row : rows) ids.push_back(row[0].as<std::int64_t>());
            return ids;
        });
    }

    Result<void> put_analysis(const AnalysisRecord& a) override {
        if (a.depth < 0) return fail(ErrorCode::InvalidArgument, "negative depth");
        return guarded([&]() -> Result<void> {
            pqxx::work tx(conn_);
            exec_with(tx, R"sql(
INSERT INTO analysis(fen, depth, score_cp, mate, best_move, pv) VALUES ($1, $2, $3, $4, $5, $6)
ON CONFLICT (fen, depth) DO UPDATE SET
    score_cp = excluded.score_cp, mate = excluded.mate, best_move = excluded.best_move,
    pv = excluded.pv, updated_at = now())sql",
                      position_key(a.fen), a.depth, a.score_cp, a.mate, a.best_move, a.pv);
            tx.commit();
            return {};
        });
    }

    Result<std::optional<AnalysisRecord>> get_analysis(std::string_view fen, int min_depth) override {
        return guarded([&]() -> Result<std::optional<AnalysisRecord>> {
            pqxx::read_transaction tx(conn_);
            const auto rows = exec_with(tx, R"sql(
SELECT fen, depth, score_cp, mate, best_move, pv FROM analysis
WHERE fen = $1 AND depth >= $2 ORDER BY depth DESC LIMIT 1)sql", position_key(fen), min_depth);
            if (rows.empty()) return std::optional<AnalysisRecord>{};
            const auto row = rows[0];
            AnalysisRecord a;
            a.fen = row[0].as<std::string>();
            a.depth = row[1].as<int>();
            a.score_cp = row[2].as<std::optional<int>>();
            a.mate = row[3].as<std::optional<int>>();
            a.best_move = row[4].as<std::string>();
            a.pv = row[5].as<std::string>();
            return std::optional<AnalysisRecord>{std::move(a)};
        });
    }

    Result<std::vector<OutboxEvent>> pending_events(int limit) override {
        return guarded([&]() -> Result<std::vector<OutboxEvent>> {
            pqxx::read_transaction tx(conn_);
            const auto rows = exec_with(tx,
                "SELECT id, topic, payload, attempts FROM outbox WHERE dispatched_at IS NULL ORDER BY id LIMIT $1", limit);
            std::vector<OutboxEvent> events;
            for (const auto& row : rows)
                events.push_back({row[0].as<std::int64_t>(), row[1].as<std::string>(), row[2].as<std::string>(),
                                  row[3].as<int>()});
            return events;
        });
    }

    Result<void> mark_dispatched(std::int64_t event_id) override {
        return guarded([&]() -> Result<void> {
            pqxx::work tx(conn_);
            const auto r = exec_with(tx, "UPDATE outbox SET dispatched_at = now(), attempts = attempts + 1 WHERE id = $1",
                                     event_id);
            tx.commit();
            if (r.affected_rows() == 0) return fail(ErrorCode::NotFound, std::format("no outbox event {}", event_id));
            return {};
        });
    }

    Result<void> record_failed_attempt(std::int64_t event_id) override {
        return guarded([&]() -> Result<void> {
            pqxx::work tx(conn_);
            exec_with(tx, "UPDATE outbox SET attempts = attempts + 1 WHERE id = $1", event_id);
            tx.commit();
            return {};
        });
    }

    Result<StorageStats> stats() override {
        return guarded([&]() -> Result<StorageStats> {
            // REPEATABLE READ: every query sees the same snapshot, so the counts agree.
            pqxx::transaction<pqxx::isolation_level::repeatable_read, pqxx::write_policy::read_only> tx(conn_);
            StorageStats st;
            st.games = tx.query_value<std::int64_t>("SELECT count(*) FROM games");
            st.positions = tx.query_value<std::int64_t>("SELECT count(*) FROM positions");
            st.distinct_positions = tx.query_value<std::int64_t>("SELECT count(DISTINCT fen) FROM positions");
            st.analyses = tx.query_value<std::int64_t>("SELECT count(*) FROM analysis");
            st.pending_events = tx.query_value<std::int64_t>("SELECT count(*) FROM outbox WHERE dispatched_at IS NULL");
            st.schema_version = tx.query_value<int>("SELECT coalesce(max(version), 0) FROM schema_migrations");
            tx.commit();
            return st;
        });
    }

private:
    pqxx::connection conn_;
};

}  // namespace

Result<std::unique_ptr<GameRepository>> open_postgres_repository(const std::string& url) {
    return guarded([&]() -> Result<std::unique_ptr<GameRepository>> {
        auto repo = std::make_unique<PostgresRepository>(url);
        if (auto r = repo->migrate(); !r) return std::unexpected(r.error());
        return std::unique_ptr<GameRepository>(std::move(repo));
    });
}

#endif

}  // namespace chess::storage
