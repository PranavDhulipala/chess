#pragma once
// Generators over chess positions: the lazy way to walk a game tree.
//
//   for (const Move& m : legal_moves(pos)) ...
//   for (const auto& line : move_sequences(Position::start(), 3)) ...  // 8902 lines, one at a time
//
// Note the parameters are taken *by value*. A generator runs later, when the
// consumer pulls; a `const Position&` parameter would point at whatever the
// caller passed, which may be a temporary that is long gone by then.

#include <vector>

#include "async/generator.hpp"
#include "core/position.hpp"

namespace chess::async {

// The legal moves of `pos`, one at a time.
Generator<Move> legal_moves(Position pos);

// Every sequence of exactly `depth` legal moves from `pos` (a lazy perft).
Generator<std::vector<Move>> move_sequences(Position pos, int depth);

}  // namespace chess::async
