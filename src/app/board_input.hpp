#pragma once
// Board input for the variants (track 13, part 2), without Qt: what the board
// widget needs to know to let a person drop a crazyhouse piece, castle in
// Chess960 by clicking either the rook or the king's target square, and show
// the variant's state next to the board.
//
//   for (auto [type, count] : pocket_slots(pos, Color::White)) ...  // Q R B N P
//   auto targets = drop_targets(pos, PieceType::Knight);              // dots on the board
//   if (auto m = drop_move(pos, PieceType::Knight, sq)) play(*m);
//   auto moves = moves_between(pos, from, to);                        // a click from -> to

#include <optional>
#include <string>
#include <vector>

#include "core/position.hpp"

namespace chess {

struct PocketSlot {
    PieceType type = PieceType::None;
    int count = 0;
    bool operator==(const PocketSlot&) const = default;
};
// Crazyhouse: the five pocket slots of `c`, queen first, pawn last (counts
// may be 0). Empty for any other variant.
std::vector<PocketSlot> pocket_slots(const Position& pos, Color c);

// The squares where the side to move may drop a `t` now (legal moves only:
// no pawn on the first or last rank, and a drop must not leave its king in check).
std::vector<Square> drop_targets(const Position& pos, PieceType t);
// The legal drop of `t` on `to`, if there is one.
std::optional<Move> drop_move(const Position& pos, PieceType t, Square to);

// Where the king ends up: for castling the g- or c-file square of its rank
// (Chess960 stores castling as king-takes-rook, so m.to is the rook), else m.to.
Square king_destination(const Move& m);

// The legal moves for a click (or drag) from `from` to `to`: moves landing on
// `to` (several for a promotion), or else a castling whose king lands on `to`.
// Never drops.
std::vector<Move> moves_between(const Position& pos, Square from, Square to);

// Three-check: "Checks: 2 of 3". Empty outside three-check.
std::string checks_text(const Position& pos, Color c);

}  // namespace chess
