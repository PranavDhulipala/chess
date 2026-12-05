#pragma once
// Basic chess vocabulary: colors, pieces, squares and moves.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "core/export.hpp"

namespace chess {

enum class Color : std::uint8_t { White, Black };

// ~Color::White == Color::Black
constexpr Color operator~(Color c) { return c == Color::White ? Color::Black : Color::White; }

enum class PieceType : std::uint8_t { None, Pawn, Knight, Bishop, Rook, Queen, King };

struct Piece {
    PieceType type = PieceType::None;
    Color color = Color::White;

    constexpr bool empty() const { return type == PieceType::None; }
    constexpr bool operator==(const Piece&) const = default;
};
inline constexpr Piece NoPiece{};

// 'P','N','B','R','Q','K' for white, lowercase for black, '.' for empty.
CHESS_CORE_API char to_char(Piece p);
CHESS_CORE_API std::optional<Piece> piece_from_char(char c);
// Uppercase letter used in algebraic notation: 'N','B','R','Q','K' ('P' for pawns).
CHESS_CORE_API char piece_letter(PieceType t);

// ---------------------------------------------------------------------------
// Squares are numbered 0..63:  a1 = 0, b1 = 1, ..., h1 = 7, a2 = 8, ..., h8 = 63
// so  square = rank * 8 + file  (file 0 = 'a', rank 0 = '1').
// ---------------------------------------------------------------------------
using Square = int;
inline constexpr Square NoSquare = -1;

constexpr int file_of(Square s) { return s & 7; }
constexpr int rank_of(Square s) { return s >> 3; }
constexpr Square make_square(int file, int rank) { return rank * 8 + file; }
constexpr bool on_board(int file, int rank) { return file >= 0 && file < 8 && rank >= 0 && rank < 8; }

CHESS_CORE_API std::string square_name(Square s);                      // 12 -> "e2"
CHESS_CORE_API std::optional<Square> parse_square(std::string_view s);  // "e2" -> 12

// Castling rights are stored as bit flags.
enum CastlingRights : std::uint8_t {
    NoCastling = 0,
    WhiteKingSide = 1,
    WhiteQueenSide = 2,
    BlackKingSide = 4,
    BlackQueenSide = 8,
};

// Extra information the board needs to play a move correctly.
enum class MoveFlag : std::uint8_t {
    Normal,
    DoublePush,   // pawn moves two squares (may allow en passant next move)
    EnPassant,    // pawn captures en passant
    CastleKing,   // O-O
    CastleQueen,  // O-O-O
    Promotion,    // pawn reaches the last rank; see Move::promotion
};

struct Move {
    Square from = NoSquare;
    Square to = NoSquare;
    PieceType promotion = PieceType::None;
    MoveFlag flag = MoveFlag::Normal;

    constexpr bool operator==(const Move&) const = default;
};

}  // namespace chess
