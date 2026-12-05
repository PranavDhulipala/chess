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

//
// On Windows the backend lives in its own DLL, chess_storage_pg, which
// exports only the three functions below. Why: pqxx.dll exports
// std::basic_string_view members (its zview class derives from
// std::string_view), so any program linking pqxx.lib can get "already
// defined" link errors for them (LNK2005). Behind a DLL with a tiny C++
// surface, libpqxx and its link quirks stay private: an "ABI firewall".
// (Its interface passes std:: types, so the DLL and the program must use the
// same compiler and runtime; a plugin boundary for strangers would use a C API.)

#include <memory>
#include <span>
#include <string>

#include "storage/migrations.hpp"
#include "storage/repository.hpp"

#if defined(_WIN32) && defined(CHESSCPP_PG_SHARED)
#ifdef CHESSCPP_PG_BUILDING
#define CHESSCPP_PG_API __declspec(dllexport)
#else
#define CHESSCPP_PG_API __declspec(dllimport)
#endif
#else
#define CHESSCPP_PG_API
#endif

namespace chess::storage {

CHESSCPP_PG_API bool postgres_available();

// `url`: a libpq connection string, e.g. "postgresql://user:pw@localhost/chess".
// Connects and migrates the schema to the latest version.
CHESSCPP_PG_API Result<std::unique_ptr<GameRepository>> open_postgres_repository(const std::string& url);

// The PostgreSQL dialect of game_db_migrations(): same versions, same meaning.
CHESSCPP_PG_API std::span<const Migration> postgres_migrations();

}  // namespace chess::storage
