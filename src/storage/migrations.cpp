#include "storage/migrations.hpp"

#include <array>
#include <format>

namespace chess::storage {

namespace {

constexpr std::array kGameDbMigrations{
    Migration{1, "games and positions",
              R"sql(
CREATE TABLE games (
    id         INTEGER PRIMARY KEY,
    white      TEXT NOT NULL DEFAULT '',
    black      TEXT NOT NULL DEFAULT '',
    result     TEXT NOT NULL DEFAULT '*',
    start_fen  TEXT NOT NULL,
    moves      TEXT NOT NULL DEFAULT '',          -- UCI moves separated by spaces
    created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%SZ', 'now'))
);
-- Every position of every game, keyed by the first four FEN fields
-- (placement, side to move, castling, en passant), so transpositions match.
CREATE TABLE positions (
    game_id INTEGER NOT NULL REFERENCES games(id) ON DELETE CASCADE,
    ply     INTEGER NOT NULL,
    fen     TEXT NOT NULL,
    PRIMARY KEY (game_id, ply)
) WITHOUT ROWID;
CREATE INDEX positions_by_fen ON positions(fen);
)sql"},
    Migration{2, "analysis cache",
              R"sql(
CREATE TABLE analysis (
    fen        TEXT NOT NULL,
    depth      INTEGER NOT NULL,
    score_cp   INTEGER,                            -- NULL when the score is a mate
    mate       INTEGER,                            -- moves to mate, NULL otherwise
    best_move  TEXT NOT NULL,
    pv         TEXT NOT NULL DEFAULT '',
    updated_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%SZ', 'now')),
    PRIMARY KEY (fen, depth)
) WITHOUT ROWID;
)sql"},
    Migration{3, "transactional outbox",
              R"sql(
CREATE TABLE outbox (
    id            INTEGER PRIMARY KEY,
    topic         TEXT NOT NULL,
    payload       TEXT NOT NULL,
    created_at    TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%SZ', 'now')),
    attempts      INTEGER NOT NULL DEFAULT 0,
    dispatched_at TEXT
);
-- A partial index: only undispatched events are indexed, so it stays tiny.
CREATE INDEX outbox_pending ON outbox(id) WHERE dispatched_at IS NULL;
)sql"},
    Migration{4, "games.event (additive change: old readers ignore it)",
              R"sql(
ALTER TABLE games ADD COLUMN event TEXT NOT NULL DEFAULT '';
)sql"},
};

}  // namespace

std::span<const Migration> game_db_migrations() { return kGameDbMigrations; }

Result<int> schema_version(Database& db) {
    auto exists = db.query_int(
        "SELECT count(*) FROM sqlite_master WHERE type = 'table' AND name = 'schema_migrations'");
    if (!exists) return std::unexpected(exists.error());
    if (*exists == 0) return 0;
    auto version = db.query_int("SELECT coalesce(max(version), 0) FROM schema_migrations");
    if (!version) return std::unexpected(version.error());
    return static_cast<int>(*version);
}

Result<int> migrate(Database& db, std::span<const Migration> migrations) {
    // BEGIN SOLUTION(track12): Create schema_migrations if needed; refuse a database newer than the list; apply each missing migration and record it in one transaction; return how many were applied.
    if (auto r = db.exec(R"sql(
CREATE TABLE IF NOT EXISTS schema_migrations (
    version     INTEGER PRIMARY KEY,
    description TEXT NOT NULL,
    applied_at  TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%SZ', 'now'))
))sql");
        !r)
        return std::unexpected(r.error());

    int previous = 0;
    for (const auto& m : migrations) {
        if (m.version <= previous)
            return fail(ErrorCode::Schema, std::format("migration {} is out of order", m.version));
        previous = m.version;
    }

    auto current = schema_version(db);
    if (!current) return std::unexpected(current.error());
    if (*current > previous)
        return fail(ErrorCode::Schema,
                    std::format("database schema version {} is newer than this program ({})", *current, previous));

    int applied = 0;
    for (const auto& m : migrations) {
        if (m.version <= *current) continue;
        auto tx = Transaction::begin(db);
        if (!tx) return std::unexpected(tx.error());
        if (auto r = db.exec(m.sql); !r)
            return fail(ErrorCode::Schema, std::format("migration {} ({}): {}", m.version, m.description, r.error().message));
        auto record = db.prepare("INSERT INTO schema_migrations(version, description) VALUES (?, ?)");
        if (!record) return std::unexpected(record.error());
        if (auto r = record->bind_all(m.version, m.description); !r) return std::unexpected(r.error());
        if (auto r = record->run(); !r) return std::unexpected(r.error());
        if (auto r = tx->commit(); !r) return std::unexpected(r.error());
        ++applied;
    }
    return applied;
    // STUB (void)db; (void)migrations;
    // STUB return not_implemented();
    // END SOLUTION
}

}  // namespace chess::storage
