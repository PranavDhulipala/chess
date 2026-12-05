#pragma once
// Handicap ("odds") games (track 13): the stronger player starts without
// some material.
//
//   auto pos = HandicapBuilder(Color::White).preset(Handicap::Rook).build();
//   auto pos = HandicapBuilder(Color::White).remove(sq("b1")).remove(sq("g1")).build();
//
// The builder starts from the normal start position (or any position you
// give it), takes pieces away, then fixes what that changes: a castling
// right whose rook is gone is dropped, and the result must still be a legal
// position (two kings, side not to move not in check, ...).
//
// Presets, for the giver (the side that gives the odds):
//   Queen        the queen (d1 / d8)
//   Rook         the queen's rook (a1 / a8); queenside castling goes with it
//   Knight       the queen's knight (b1 / b8)
//   TwoPieces    both knights (b1 + g1 / b8 + g8)
//   PawnAndMove  the f-pawn (f2 / f7), and the other side moves first

#include <expected>
#include <string>
#include <string_view>
#include <vector>

#include "core/position.hpp"

namespace chess {

enum class Handicap : std::uint8_t { None, Queen, Rook, Knight, TwoPieces, PawnAndMove };

std::string_view handicap_name(Handicap h);                 // "Queen odds", "Pawn and move", ...
std::optional<Handicap> parse_handicap(std::string_view s);  // "queen", "rook", "knight", "two-pieces", "pawn-and-move", "none"

class HandicapBuilder {
public:
    explicit HandicapBuilder(Color giver, Position start = Position::start());

    HandicapBuilder& preset(Handicap h);
    HandicapBuilder& remove(Square s);  // any piece but a king, of either side

    Color giver() const { return giver_; }
    const std::vector<Square>& removed() const { return removed_; }

    // The position, or why it can't be built (an empty square, a king, an
    // illegal result).
    std::expected<Position, std::string> build() const;

private:
    Color giver_;
    Position start_;
    std::vector<Square> removed_;
    bool receiver_moves_first_ = false;
};

}  // namespace chess
