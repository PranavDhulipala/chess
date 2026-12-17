/**
 * @file plan.hpp
 * @brief "Get this piece to that square": the distances and moves behind a
 *        strategy's Reach goal (strategy.hpp), and following a piece through a game.
 *
 * "Closer" is counted in moves for that piece alone, as if the other side
 * stood still: own pieces and the enemy king block it, other enemy pieces
 * can be captured on the way (a move each). So moving a blocking piece out
 * of the way also counts as progress (a pawn step that opens the rook's file).
 *
 * No Qt, no engine: pure functions on Position, tested in tests/app/plan_tests.cpp.
 */
#pragma once

#include <array>
#include <optional>
#include <vector>

#include "core/position.hpp"

namespace chess {

/**
 * @brief The fewest moves a piece needs to reach each square, every other
 *        piece standing still. Checks and pins are ignored; a pawn stops when it promotes.
 * @param pos The position.
 * @param from The square of the piece.
 * @return The distance for each square, -1 where it can't get; all -1 if
 *         there is no piece on `from`.
 */
std::array<int, 64> reach_distances(const Position& pos, Square from);

/**
 * @brief The fewest moves a piece needs to reach one square, every other
 *        piece standing still (see reach_distances()).
 * @param pos The position.
 * @param from The square of the piece.
 * @param target The square to reach.
 * @return The distance, or nullopt if there is no piece on `from` or it can't get there.
 */
std::optional<int> goal_distance(const Position& pos, Square from, Square target);

/**
 * @brief Where a piece stands after a move (castling moves the rook as well as the king).
 * @param before The position the move is played in.
 * @param piece The square of the piece before the move.
 * @param m The move.
 * @return The piece's square after the move, or NoSquare if `m` captures it
 *         (or `piece` is NoSquare).
 */
Square follow_piece(const Position& before, Square piece, const Move& m);

/**
 * @brief The legal moves of the side to move that bring a piece closer to a
 *        square, including moves of other pieces that clear its way.
 * @param pos The position.
 * @param piece The square of the piece.
 * @param target The square it should reach.
 * @return The moves; empty if the piece isn't the side to move's, is already
 *         there, or no move helps (the plan is stuck).
 */
std::vector<Move> moves_toward(const Position& pos, Square piece, Square target);

}  // namespace chess
