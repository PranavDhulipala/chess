#pragma once
// Versioned, idempotent schema migrations.
//
// The schema is the result of applying a list of numbered migrations in
// order. The table `schema_migrations` records which ones a database has.
// migrate() applies only the missing ones, each inside its own transaction
// together with its bookkeeping row, so:
//   - running it twice changes nothing (idempotent),
//   - a crash in the middle leaves the database at a well-defined version,
//   - a database written by a *newer* program (unknown versions) is refused
//     instead of being silently misread.
//
// Rules for writing migrations (see docs/api-design.md):
//   - never edit a migration that has shipped; add a new one,
//   - prefer additive changes (new table, new column with a DEFAULT) so that
//     an older program can still read the new schema.

#include <span>
#include <string_view>

#include "storage/error.hpp"
#include "storage/sqlite.hpp"

namespace chess::storage {

struct Migration {
    int version;                  // 1, 2, 3, ... strictly increasing
    std::string_view description;
    std::string_view sql;         // may hold several statements
};

// The migrations of the ChessCpp game database (SQLite dialect).
std::span<const Migration> game_db_migrations();

// The highest version recorded in `db` (0 for a fresh database).
Result<int> schema_version(Database& db);

// Applies the migrations `db` does not have yet. Returns how many it applied.
Result<int> migrate(Database& db, std::span<const Migration> migrations);

}  // namespace chess::storage
