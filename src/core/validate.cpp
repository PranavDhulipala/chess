/**
 * @file validate.cpp
 * @brief check_position(): piece counts, castling rights and the en passant square.
 */
#include "core/validate.hpp"

#include <array>
#include <format>

namespace chess {

std::expected<void, std::string> check_position(const Position& pos) {
    std::array<int, 2> pieces{}, pawns{};
    for (Square s = 0; s < 64; ++s) {
        const Piece p = pos.at(s);
        if (p.empty()) continue;
        const auto side = static_cast<std::size_t>(p.color);
        ++pieces[side];
        if (p.type == PieceType::Pawn) ++pawns[side];
    }
    for (std::size_t side = 0; side < 2; ++side) {
        const char* name = side == 0 ? "White" : "Black";
        if (pieces[side] > 16)
            return std::unexpected(std::format("{} has {} pieces; at most 16 are possible", name, pieces[side]));
        if (pawns[side] > 8)
            return std::unexpected(std::format("{} has {} pawns; at most 8 are possible", name, pawns[side]));
    }

    struct Right {
        int flag;
        char letter;
        Color color;
        Square king, rook;
    };
    constexpr std::array<Right, 4> rights{{
        {WhiteKingSide, 'K', Color::White, make_square(4, 0), make_square(7, 0)},
        {WhiteQueenSide, 'Q', Color::White, make_square(4, 0), make_square(0, 0)},
        {BlackKingSide, 'k', Color::Black, make_square(4, 7), make_square(7, 7)},
        {BlackQueenSide, 'q', Color::Black, make_square(4, 7), make_square(0, 7)},
    }};
    for (const Right& r : rights) {
        if (!(pos.castling_rights() & r.flag)) continue;
        if (pos.at(r.king) != Piece{PieceType::King, r.color} || pos.at(r.rook) != Piece{PieceType::Rook, r.color})
            return std::unexpected(std::format("castling right '{}' needs the king on {} and a rook on {}", r.letter,
                                               square_name(r.king), square_name(r.rook)));
    }

    // White to move: Black just played a double push, say d7-d5, so the en
    // passant square is d6 (rank 6), d6 and d7 are empty and d5 holds a black
    // pawn. Mirror it for Black to move. Anything else would let the move
    // generator "capture" a piece that is not there (or one of our own).
    if (const Square ep = pos.en_passant_square(); ep != NoSquare) {
        const Color us = pos.side_to_move(), them = ~us;
        const int forward = us == Color::White ? 8 : -8;  // the direction our pawns move
        const int expected_rank = us == Color::White ? 5 : 2;
        if (ep < 0 || ep > 63 || rank_of(ep) != expected_rank || !pos.at(ep).empty() || !pos.at(ep + forward).empty() ||
            pos.at(ep - forward) != Piece{PieceType::Pawn, them})
            return std::unexpected(
                std::format("en passant square {} does not follow a double pawn push", square_name(ep)));
    }
    return {};
}

}  // namespace chess
