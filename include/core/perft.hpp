/**
 * @file perft.hpp
 * @brief perft ("performance test"): counts every move sequence of a given length.
 *
 * The counts for well-known positions are published, so matching them shows
 * the move generator is correct, including castling, en passant and
 * promotions. perft is also a handy benchmark of the generator.
 */
#pragma once

#include <cstdint>
#include <utility>
#include <vector>

#include "core/position.hpp"

namespace chess {

/**
 * @brief Counts the leaf nodes of the legal move tree.
 * @param pos The root position.
 * @param depth The number of plies; 0 or less counts the root itself.
 * @return The number of positions reached by legal sequences of exactly `depth` moves.
 */
std::uint64_t perft(const Position& pos, int depth);

/**
 * @brief perft split by first move, for tracking down generator bugs.
 *
 * Compare the output against Stockfish's "go perft N" and look at the moves
 * whose counts differ.
 *
 * @param pos The root position.
 * @param depth The number of plies, counting the first move.
 * @return One (move, count below it) pair per legal move in `pos`.
 */
std::vector<std::pair<Move, std::uint64_t>> perft_divide(const Position& pos, int depth);

}  // namespace chess
