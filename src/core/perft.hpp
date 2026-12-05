#pragma once
// perft ("performance test"): count every position reachable in exactly
// `depth` moves. The numbers for well-known positions are published, so if
// ours match, the move generator is correct, including castling, en passant
// and promotions. It is also a handy benchmark.

#include <cstdint>
#include <utility>
#include <vector>

#include "core/export.hpp"
#include "core/position.hpp"

namespace chess {

CHESS_CORE_API std::uint64_t perft(const Position& pos, int depth);

// Per first move: (move, number of positions below it). Used to find bugs:
// compare against Stockfish's "go perft N" output and look where they differ.
CHESS_CORE_API std::vector<std::pair<Move, std::uint64_t>> perft_divide(const Position& pos, int depth);

}  // namespace chess
