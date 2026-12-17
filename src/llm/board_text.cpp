/**
 * @file board_text.cpp
 * @brief Writes a position as a diagram, piece lists, castling rights and legal moves.
 */
#include "llm/board_text.hpp"

#include <format>

#include "core/notation.hpp"

namespace chess::llm {

namespace {

std::string pieces(const Position& pos, Color c) {
    std::string out;
    for (const PieceType type : {PieceType::King, PieceType::Queen, PieceType::Rook, PieceType::Bishop, PieceType::Knight, PieceType::Pawn}) {
        std::string squares;
        for (Square s = 0; s < 64; ++s)
            if (pos.at(s) == Piece{type, c}) squares += (squares.empty() ? "" : " ") + square_name(s);
        if (!squares.empty()) out += std::format("  {}: {}\n", piece_name(type), squares);
    }
    return out;
}

}  // namespace

std::string board_text(const Position& pos, Color side) {
    std::string out = std::format("You play {}. It is {}'s turn.\n\nThe board (White at the bottom, capitals are White):\n",
                                  color_name(side), color_name(pos.side_to_move()));
    for (int rank = 7; rank >= 0; --rank) {
        out += std::format("{} ", rank + 1);
        for (int file = 0; file < 8; ++file) out += std::format(" {}", to_char(pos.at(make_square(file, rank))));
        out += '\n';
    }
    out += "   a b c d e f g h\n\n";
    out += std::format("{} pieces:\n{}{} pieces:\n{}", color_name(side), pieces(pos, side), color_name(~side), pieces(pos, ~side));
    const auto rights = pos.castling_rights();
    const auto can = [&](Color c) {
        const bool k = rights & (c == Color::White ? WhiteKingSide : BlackKingSide);
        const bool q = rights & (c == Color::White ? WhiteQueenSide : BlackQueenSide);
        return k && q ? std::string("both sides") : k ? std::string("king side") : q ? std::string("queen side") : std::string("no more");
    };
    out += std::format("Castling: White {}, Black {}.\n", can(Color::White), can(Color::Black));
    std::string moves;
    for (const Move& m : pos.legal_moves()) moves += (moves.empty() ? "" : " ") + to_san(pos, m);
    out += std::format("{}'s legal moves: {}\n", color_name(pos.side_to_move()), moves);
    return out;
}

}  // namespace chess::llm
