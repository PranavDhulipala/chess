/**
 * @file types.hpp
 * @brief Basic chess vocabulary: colors, pieces, squares, castling rights and moves.
 */
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>


namespace chess {

/** @brief A side; its underlying value (0 or 1) is used as an array index. */
enum class Color : std::uint8_t { White, Black };

/**
 * @brief The other color.
 * @param c A color.
 * @return Black for White and White for Black.
 */
constexpr Color operator~(Color c) { return c == Color::White ? Color::Black : Color::White; }

/** @brief A kind of piece; None marks an empty square. */
enum class PieceType : std::uint8_t { None, Pawn, Knight, Bishop, Rook, Queen, King };

/**
 * @brief A color's name, for people.
 * @param c The color.
 * @return "White" or "Black".
 */
constexpr std::string_view color_name(Color c) { return c == Color::White ? "White" : "Black"; }
/**
 * @brief A piece type's name, for people.
 * @param t The type.
 * @return "pawn", "knight", ..., "king"; "nothing" for None.
 */
constexpr std::string_view piece_name(PieceType t) {
    constexpr std::string_view names[] = {"nothing", "pawn", "knight", "bishop", "rook", "queen", "king"};
    return names[static_cast<int>(t)];
}
/**
 * @brief Parses a piece type's name.
 * @param name Lowercase text such as "knight".
 * @return The type, or nullopt if `name` is not one (or is "nothing").
 */
std::optional<PieceType> parse_piece_name(std::string_view name);

/** @brief A piece of one color; a default Piece is an empty square. */
struct Piece {
    PieceType type = PieceType::None;
    Color color = Color::White;

    /** @brief True for the empty square (type None), whatever the color. */
    constexpr bool empty() const { return type == PieceType::None; }
    constexpr bool operator==(const Piece&) const = default;
};
/** @brief The empty square. */
inline constexpr Piece NoPiece{};

/**
 * @brief The FEN letter of a piece.
 * @param p The piece.
 * @return 'P','N','B','R','Q','K' for White, lowercase for Black, '.' for an empty square.
 */
char to_char(Piece p);
/**
 * @brief Parses a FEN piece letter.
 * @param c The letter; uppercase means White.
 * @return The piece, or nullopt if `c` is not one of "pnbrqk" in either case.
 */
std::optional<Piece> piece_from_char(char c);
/**
 * @brief The uppercase letter of a piece type in algebraic notation.
 * @param t The piece type.
 * @return 'P','N','B','R','Q' or 'K'; '?' for None.
 */
char piece_letter(PieceType t);

// ---------------------------------------------------------------------------
// Squares are numbered 0..63:  a1 = 0, b1 = 1, ..., h1 = 7, a2 = 8, ..., h8 = 63
// so  square = rank * 8 + file  (file 0 = 'a', rank 0 = '1').
// ---------------------------------------------------------------------------

/** @brief A square index, rank * 8 + file; NoSquare (-1) means none. */
using Square = int;
/** @brief No square (e.g. no en passant target). */
inline constexpr Square NoSquare = -1;

/** @brief The file of a square, 0 ('a') to 7 ('h'). */
constexpr int file_of(Square s) { return s & 7; }
/** @brief The rank of a square, 0 ('1') to 7 ('8'). */
constexpr int rank_of(Square s) { return s >> 3; }
/**
 * @brief Builds a square from its coordinates.
 * @param file 0 ('a') to 7 ('h').
 * @param rank 0 ('1') to 7 ('8').
 * @return rank * 8 + file; not checked, see on_board().
 */
constexpr Square make_square(int file, int rank) { return rank * 8 + file; }
/**
 * @brief Tests whether coordinates lie on the board.
 * @param file A file, possibly out of range.
 * @param rank A rank, possibly out of range.
 * @return True if both are in 0..7.
 */
constexpr bool on_board(int file, int rank) { return file >= 0 && file < 8 && rank >= 0 && rank < 8; }

/**
 * @brief The algebraic name of a square.
 * @param s A square.
 * @return E.g. "e2" for 12; "-" if `s` is not in 0..63.
 */
std::string square_name(Square s);
/**
 * @brief Parses an algebraic square name.
 * @param s Lowercase text such as "e2".
 * @return The square (12 for "e2"), or nullopt if `s` is not a square name.
 */
std::optional<Square> parse_square(std::string_view s);

/** @brief Castling rights as bit flags; a position's rights are a bitwise OR of them. */
enum CastlingRights : std::uint8_t {
    NoCastling = 0,
    WhiteKingSide = 1,
    WhiteQueenSide = 2,
    BlackKingSide = 4,
    BlackQueenSide = 8,
};

/** @brief What kind of move a Move is, beyond its from and to squares. */
enum class MoveFlag : std::uint8_t {
    Normal,
    DoublePush,   // pawn moves two squares (may allow en passant next move)
    EnPassant,    // pawn captures en passant
    CastleKing,   // O-O
    CastleQueen,  // O-O-O
    Promotion,    // pawn reaches the last rank; see Move::promotion
};

/**
 * @brief A move. For castling, `from` and `to` are the king's squares.
 */
struct Move {
    Square from = NoSquare;
    Square to = NoSquare;
    PieceType promotion = PieceType::None;  // the new piece when flag is Promotion, else None
    MoveFlag flag = MoveFlag::Normal;


    constexpr bool operator==(const Move&) const = default;
};

}  // namespace chess
