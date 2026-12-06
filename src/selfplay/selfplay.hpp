#pragma once
// Self-play data for NNUE retraining (track 10D).
//
// Our engine plays itself at a fixed number of nodes per move, from a few
// random opening plies. Every quiet position of a game becomes one training
// record: the board, the search score (side to move) and the game's result
// (side to move). The trainer (python/nnue_selfplay_train.py) learns from a
// blend of both.
//
//   chess_selfplay --games 1000 --nodes 5000 --threads 8 --out gen1.bin
//
// Record format: 36 bytes, little-endian, no header (so files concatenate):
//   board[32]   two squares per byte: square 2k in the low nibble, 2k+1 high;
//               a nibble is 0 (empty) or type (1 pawn .. 6 king) | 8 for Black
//   stm         0 White, 1 Black
//   result      0 loss, 1 draw, 2 win, for the side to move
//   score       int16, centipawns for the side to move

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <random>
#include <vector>

#include "core/position.hpp"
#include "search/evaluator.hpp"

namespace chess::selfplay {

struct Record {
    std::array<std::uint8_t, 32> board{};
    std::uint8_t stm = 0;
    std::uint8_t result = 1;
    std::int16_t score = 0;
};
static_assert(sizeof(Record) == 36, "the file format is 36 bytes per record");

Record encode(const Position& pos, int score);
// The placement and side to move back (no castling or en passant: the network doesn't see them).
Position decode(const Record& r);

struct Settings {
    std::uint64_t nodes = 5000;  // per move
    int random_plies = 8;        // uniformly random moves first, for variety (not recorded)
    int max_plies = 400;         // then a draw
    int score_limit = 3000;      // |score| above this is not recorded (mates, lost causes)
    // Adjudication, on the search score from White's view:
    int resign_cp = 1500, resign_plies = 6;
    int draw_after_ply = 80, draw_cp = 10, draw_plies = 12;
};

// One game. Returns its quiet positions, results filled in. `rng` picks the
// random opening moves; the rest is deterministic for one search thread.
std::vector<Record> play_game(search::Evaluator& eval, const Settings& settings, std::mt19937_64& rng);

struct RunStats {
    std::uint64_t games = 0, positions = 0, duplicates = 0;
    double seconds = 0;
};

// `games` games on `threads` threads, each with its own clone of `eval`.
// Positions seen before (same Zobrist hash) in this run are dropped. Records
// go to `sink` under a lock, one game at a time.
RunStats run(const search::Evaluator& eval, const Settings& settings, int games, int threads, std::uint64_t seed,
             const std::function<void(const std::vector<Record>&)>& sink,
             const std::function<void(const RunStats&)>& progress = {});

}  // namespace chess::selfplay
