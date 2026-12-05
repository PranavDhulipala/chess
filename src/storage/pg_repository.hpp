#pragma once
// GameRepository on PostgreSQL (libpqxx), for chess_server: many clients,
// one database server. Same interface and the same behaviour as
// SqliteRepository; tests run one contract against both.
//
// Built only when libpqxx is found (then CHESSCPP_HAS_POSTGRES is defined);
// otherwise open_postgres_repository() returns ErrorCode::Unavailable, so
// callers need no #ifdefs.
//
// Like SqliteRepository, one repository = one connection = one thread at a
// time; pool them with ConnectionPool<GameRepository>.
//
// Differences worth knowing (see docs/labs/track12.md):
//   - add_game runs at READ COMMITTED (the PostgreSQL default); stats() runs
//     at REPEATABLE READ so its counts come from one snapshot.
//   - migrate takes a transaction-level advisory lock, so two servers
//     starting at once don't both try to apply migration N.

#include <memory>
#include <span>
#include <string>

#include "storage/migrations.hpp"
#include "storage/repository.hpp"

namespace chess::storage {

bool postgres_available();

// `url`: a libpq connection string, e.g. "postgresql://user:pw@localhost/chess".
// Connects and migrates the schema to the latest version.
Result<std::unique_ptr<GameRepository>> open_postgres_repository(const std::string& url);

// The PostgreSQL dialect of game_db_migrations(): same versions, same meaning.
std::span<const Migration> postgres_migrations();

}  // namespace chess::storage
