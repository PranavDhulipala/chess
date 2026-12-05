#include "core/validate.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <vector>

namespace chess {

namespace {

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

std::vector<std::string_view> fields_of(std::string_view text) {
    std::vector<std::string_view> fields;
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && is_space(text[i])) ++i;
        const std::size_t start = i;
        while (i < text.size() && !is_space(text[i])) ++i;
        if (i > start) fields.push_back(text.substr(start, i - start));
    }
    return fields;
}

Validation check_counter(std::string_view field, std::string_view name) {
    // BEGIN SOLUTION(track3): A move counter must be 1..MaxCounterDigits ASCII digits (no sign, no spaces, no overflow).
    if (field.empty() || field.size() > MaxCounterDigits)
        return std::unexpected(std::format("{} must have 1 to {} digits", name, MaxCounterDigits));
    if (!std::ranges::all_of(field, [](char c) { return c >= '0' && c <= '9'; }))
        return std::unexpected(std::format("{} must be a non-negative number, not '{}'", name, field));
    return {};
    // STUB (void)field, (void)name;
    // STUB return {};
    // END SOLUTION
}

}  // namespace

Validation check_fen_text(std::string_view fen) {
    // BEGIN SOLUTION(track3): Bound the length, allow only printable ASCII (and whitespace), require 2 to 6 fields.
    if (fen.size() > MaxFenLength)
        return std::unexpected(std::format("FEN is {} characters long; the limit is {}", fen.size(), MaxFenLength));
    for (const char c : fen) {
        const auto u = static_cast<unsigned char>(c);
        if (!is_space(c) && (u < 0x21 || u > 0x7e))
            return std::unexpected(std::format("FEN contains a control or non-ASCII byte (0x{:02x})", u));
    }
    const auto fields = fields_of(fen);
    if (fields.size() < 2 || fields.size() > 6)
        return std::unexpected(std::format("FEN has {} fields; expected 2 to 6", fields.size()));
    // STUB const std::vector<std::string_view> fields = fields_of(fen);
    // END SOLUTION
    if (fields.size() >= 5)
        if (auto ok = check_counter(fields[4], "the halfmove clock"); !ok) return ok;
    if (fields.size() >= 6)
        if (auto ok = check_counter(fields[5], "the fullmove number"); !ok) return ok;
    return {};
}

Validation check_position(const Position& pos) {
    // BEGIN SOLUTION(track3): Count pieces: at most 16 per side, at most 8 pawns per side.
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
        if (pieces[side] > MaxPiecesPerSide)
            return std::unexpected(
                std::format("{} has {} pieces; at most {} are possible", name, pieces[side], MaxPiecesPerSide));
        if (pawns[side] > MaxPawnsPerSide)
            return std::unexpected(
                std::format("{} has {} pawns; at most {} are possible", name, pawns[side], MaxPawnsPerSide));
    }
    // STUB (void)pos;
    // END SOLUTION

    // BEGIN SOLUTION(track3): Each castling right needs its king and rook on their starting squares.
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
    // END SOLUTION

    // BEGIN SOLUTION(track3): An en passant square must be one a pawn of the other side has just skipped.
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
    // END SOLUTION
    return {};
}

}  // namespace chess
