#pragma once
// The storage interface the rest of ChessCpp uses: games, the positions they
// reach, cached engine analysis, and the outbox of events to publish.
//
// GameRepository is an abstract interface with two implementations:
//   SqliteRepository    (sqlite_repository.hpp)  the desktop app, the CLI, tests
//   PostgreSQL          (pg_repository.hpp)      chess_server, many clients
// Code written against GameRepository works with both; the tests in
// tests/storage_tests.cpp run the same contract against each backend.
//
// Stability: this header is part of the public storage API. See
// docs/api-design.md for what may change between versions and how.

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/position.hpp"
#include "storage/error.hpp"

namespace chess::storage {

using GameId = std::int64_t;

struct GameRecord {
    GameId id = 0;                     // assigned by add_game
    std::string white;
    std::string black;
    std::string event;                 // added in schema v4
    std::string result = "*";          // "1-0", "0-1", "1/2-1/2" or "*"
    std::string start_fen = std::string(StartFen);
    std::vector<std::string> moves;    // UCI ("e2e4", "e7e8q")
    std::string created_at;            // ISO 8601 UTC, set by the database

    bool operator==(const GameRecord&) const = default;
};

struct AnalysisRecord {
    std::string fen;                   // any FEN; stored by position_key(fen)
    int depth = 0;
    std::optional<int> score_cp;       // centipawns, side to move's view
    std::optional<int> mate;           // moves to mate (negative: getting mated)
    std::string best_move;             // UCI
    std::string pv;                    // UCI moves separated by spaces

    bool operator==(const AnalysisRecord&) const = default;
};

struct OutboxEvent {
    std::int64_t id = 0;               // increasing; consumers dedupe on it
    std::string topic;                 // e.g. "game.saved"
    std::string payload;               // JSON text
    int attempts = 0;
};

struct StorageStats {
    std::int64_t games = 0;
    std::int64_t positions = 0;
    std::int64_t distinct_positions = 0;
    std::int64_t analyses = 0;
    std::int64_t pending_events = 0;
    int schema_version = 0;
};

class GameRepository {
public:
    virtual ~GameRepository() = default;

    // Stores a finished (or unfinished) game. The moves must be legal from
    // start_fen. In ONE transaction it writes the game, every position it
    // reached, and a "game.saved" outbox event: either all of it or none.
    virtual Result<GameId> add_game(const GameRecord& game) = 0;
    virtual Result<std::optional<GameRecord>> get_game(GameId id) = 0;
    // Newest first.
    virtual Result<std::vector<GameRecord>> list_games(int limit, int offset = 0) = 0;
    // Games that reached this position (any move counters), oldest first.
    virtual Result<std::vector<GameId>> find_games_with_position(std::string_view fen) = 0;

    // Inserts or replaces the analysis for (position, depth).
    virtual Result<void> put_analysis(const AnalysisRecord& analysis) = 0;
    // The deepest stored analysis of this position with depth >= min_depth.
    virtual Result<std::optional<AnalysisRecord>> get_analysis(std::string_view fen, int min_depth) = 0;

    // The outbox: events written by add_game, oldest first, not yet dispatched.
    virtual Result<std::vector<OutboxEvent>> pending_events(int limit) = 0;
    virtual Result<void> mark_dispatched(std::int64_t event_id) = 0;
    virtual Result<void> record_failed_attempt(std::int64_t event_id) = 0;

    virtual Result<StorageStats> stats() = 0;
};

// The part of a FEN that identifies a position for lookups: placement, side
// to move, castling rights, en passant square (the move counters dropped).
std::string position_key(std::string_view fen);

// Replays `moves` (UCI or SAN, mixed is fine) from `start_fen` and returns
// them in UCI, or InvalidArgument naming the first illegal move.
Result<std::vector<std::string>> normalize_moves(std::string_view start_fen, std::span<const std::string> moves);

// The FEN of every position of the game: [0] is the start, [i] after i moves.
Result<std::vector<std::string>> game_fens(const GameRecord& game);

// Splits "e2e4 e7e5" into {"e2e4", "e7e5"}.
std::vector<std::string> split_words(std::string_view text);
std::string join_words(std::span<const std::string> words);

}  // namespace chess::storage
