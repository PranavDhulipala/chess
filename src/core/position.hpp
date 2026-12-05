#pragma once
// A chess position: where the pieces are, whose move it is, castling rights,
// the en passant square and the move counters. Knows the rules: which moves
// are legal and how to play them.

#include <array>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

#include "core/export.hpp"
#include "core/types.hpp"

namespace chess {

inline constexpr std::string_view StartFen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

class CHESS_CORE_API Position {
public:
    Position() = default;  // empty board, White to move

    static Position start();
    // Parses a FEN string. Returns an error message for malformed or impossible positions.
    static std::expected<Position, std::string> from_fen(std::string_view fen);
    std::string fen() const;

    Piece at(Square s) const { return board_[static_cast<std::size_t>(s)]; }
    Color side_to_move() const { return side_; }
    std::uint8_t castling_rights() const { return castling_; }
    Square en_passant_square() const { return en_passant_; }
    int halfmove_clock() const { return halfmove_clock_; }
    int fullmove_number() const { return fullmove_number_; }

    Square king_square(Color c) const;
    // Is square `s` attacked by any piece of color `by`?
    bool is_attacked(Square s, Color by) const;
    bool in_check() const { return is_attacked(king_square(side_), ~side_); }

    // All legal moves for the side to move.
    std::vector<Move> legal_moves() const;

    // Plays a move that came from legal_moves(). (No legality check: fast.)
    void make_move(const Move& m);
    // Same, but returns a new position and leaves this one unchanged.
    Position after(const Move& m) const;

    // True if neither side can possibly checkmate (e.g. king vs king + knight).
    bool insufficient_material() const;
    // Same placement, side to move, castling rights and en passant square
    // (used for the threefold repetition rule; ignores move counters).
    bool same_position(const Position& other) const;

private:
    void generate_pseudo_legal(std::vector<Move>& out) const;
    void generate_castling(Square king_from, std::vector<Move>& out) const;
    Piece& square(Square s) { return board_[static_cast<std::size_t>(s)]; }

    std::array<Piece, 64> board_{};
    Color side_ = Color::White;
    std::uint8_t castling_ = NoCastling;
    Square en_passant_ = NoSquare;
    int halfmove_clock_ = 0;   // moves since the last capture or pawn move (50-move rule)
    int fullmove_number_ = 1;  // starts at 1, increases after Black moves
};

}  // namespace chess
