/**
 * @file types.cpp
 * @brief Text conversions for pieces and squares.
 */
#include "core/types.hpp"

#include <cctype>
#include <utility>

namespace chess {

char to_char(Piece p) {
    // Indexed by PieceType: None, Pawn, Knight, Bishop, Rook, Queen, King
    constexpr std::string_view letters = ".pnbrqk";
    const char c = letters[std::to_underlying(p.type)];
    if (p.empty() || p.color == Color::Black) return c;
    return static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
}

std::optional<Piece> piece_from_char(char c) {
    const auto uc = static_cast<unsigned char>(c);
    const Color color = std::isupper(uc) ? Color::White : Color::Black;
    switch (std::tolower(uc)) {
        case 'p': return Piece{PieceType::Pawn, color};
        case 'n': return Piece{PieceType::Knight, color};
        case 'b': return Piece{PieceType::Bishop, color};
        case 'r': return Piece{PieceType::Rook, color};
        case 'q': return Piece{PieceType::Queen, color};
        case 'k': return Piece{PieceType::King, color};
        default: return std::nullopt;
    }
}

char piece_letter(PieceType t) {
    constexpr std::string_view letters = "?PNBRQK";
    return letters[std::to_underlying(t)];
}

std::string square_name(Square s) {
    if (s < 0 || s > 63) return "-";
    return {static_cast<char>('a' + file_of(s)), static_cast<char>('1' + rank_of(s))};
}

std::optional<PieceType> parse_piece_name(std::string_view name) {
    for (int t = 1; t <= 6; ++t)
        if (piece_name(static_cast<PieceType>(t)) == name) return static_cast<PieceType>(t);
    return std::nullopt;
}

std::optional<Square> parse_square(std::string_view s) {
    if (s.size() != 2) return std::nullopt;
    const int file = s[0] - 'a';
    const int rank = s[1] - '1';
    if (!on_board(file, rank)) return std::nullopt;
    return make_square(file, rank);
}

}  // namespace chess
