#pragma once
// Import and export of games as JSON (built when nlohmann-json is available:
// CHESSCPP_HAS_JSON is defined then).
//
// The format is versioned, and evolves the same way the database does:
//
//   { "format": "chesscpp.games", "version": 1,
//     "games": [ { "white": "...", "black": "...", "event": "...", "result": "1-0",
//                  "start_fen": "...", "moves": ["e2e4", "e7e5"] } ] }
//
// Reading is tolerant (Postel's law): unknown fields are ignored and missing
// optional fields get their defaults, so a newer writer that *adds* fields
// does not break this reader. A different major version is refused.
// Moves may be UCI or SAN on import; they are always exported as UCI.

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "storage/repository.hpp"

namespace chess::storage {

inline constexpr int kGamesJsonVersion = 1;

std::string export_games_json(std::span<const GameRecord> games);
Result<std::vector<GameRecord>> import_games_json(std::string_view text);

}  // namespace chess::storage
