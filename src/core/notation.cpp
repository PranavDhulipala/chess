/**
 * @file notation.cpp
 * @brief UCI and SAN move notation, and the text board drawing.
 */
#include "core/notation.hpp"

#include <algorithm>
#include <cctype>
#include <format>

namespace chess {

std::string to_uci(const Move& m) {
    std::string s = square_name(m.from) + square_name(m.to);
    if (m.promotion != PieceType::None)
        s += static_cast<char>(std::tolower(static_cast<unsigned char>(piece_letter(m.promotion))));
    return s;
}

std::vector<std::string> to_uci(std::span<const Move> moves) {
    std::vector<std::string> out;
    for (const Move& m : moves) out.push_back(to_uci(m));
    return out;
}

std::optional<Move> parse_uci(const Position& pos, std::string_view uci) {
    std::string wanted(uci);
    std::ranges::transform(wanted, wanted.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    MoveList legal;
    pos.generate(legal);
    for (const Move& m : legal)
        if (to_uci(m) == wanted) return m;
    return std::nullopt;
}

std::string to_san(const Position& pos, const Move& m) {
    const Piece piece = pos.at(m.from);
    std::string san;

    if (m.flag == MoveFlag::CastleKing) {
        san = "O-O";
    } else if (m.flag == MoveFlag::CastleQueen) {
        san = "O-O-O";
    } else if (piece.type == PieceType::Pawn) {
        const bool capture = file_of(m.from) != file_of(m.to);
        if (capture) san += std::format("{}x", static_cast<char>('a' + file_of(m.from)));
        san += square_name(m.to);
        if (m.promotion != PieceType::None) san += std::format("={}", piece_letter(m.promotion));
    } else {
        san += piece_letter(piece.type);
        // Disambiguation: another identical piece can also reach the target square.
        bool ambiguous = false, same_file = false, same_rank = false;
        MoveList legal;
        pos.generate(legal);
        for (const Move& other : legal) {
            if (other.to != m.to || other.from == m.from || pos.at(other.from) != piece) continue;
            ambiguous = true;
            same_file |= file_of(other.from) == file_of(m.from);
            same_rank |= rank_of(other.from) == rank_of(m.from);
        }
        if (ambiguous) {
            if (!same_file) san += static_cast<char>('a' + file_of(m.from));
            else if (!same_rank) san += static_cast<char>('1' + rank_of(m.from));
            else san += square_name(m.from);
        }
        if (!pos.at(m.to).empty()) san += 'x';
        san += square_name(m.to);
    }

    const Position next = pos.after(m);
    if (next.in_check()) {
        MoveList replies;
        next.generate(replies);
        san += replies.empty() ? '#' : '+';
    }
    return san;
}

std::optional<Move> parse_san(const Position& pos, std::string_view san) {
    auto strip = [](std::string_view s) {
        std::string out(s);
        while (!out.empty() && std::string_view("+#!?").find(out.back()) != std::string_view::npos) out.pop_back();
        std::ranges::replace(out, '0', 'O');  // accept "0-0" for castling
        return out;
    };
    const std::string wanted = strip(san);
    MoveList legal;
    pos.generate(legal);
    for (const Move& m : legal)
        if (strip(to_san(pos, m)) == wanted) return m;
    return std::nullopt;
}

std::string ascii_board(const Position& pos) {
    std::string out = "  +-----------------+\n";
    for (int rank = 7; rank >= 0; --rank) {
        out += std::format("{} |", rank + 1);
        for (int file = 0; file < 8; ++file) out += std::format(" {}", to_char(pos.at(make_square(file, rank))));
        out += " |\n";
    }
    out += "  +-----------------+\n    a b c d e f g h\n";
    return out;
}

}  // namespace chess
