#include "core/notation.hpp"

#include <algorithm>
#include <cctype>
#include <format>

namespace chess {

std::string to_uci(const Move& m) {
    if (m.is_drop()) return std::format("{}@{}", piece_letter(m.dropped()), square_name(m.to));  // track 13: "N@e4"
    std::string s = square_name(m.from) + square_name(m.to);
    if (m.promotion != PieceType::None)
        s += static_cast<char>(std::tolower(static_cast<unsigned char>(piece_letter(m.promotion))));
    return s;
}

std::string to_uci(const Position& pos, const Move& m, bool chess960) {
    const bool castle = m.flag == MoveFlag::CastleKing || m.flag == MoveFlag::CastleQueen;
    if (!castle) return to_uci(m);
    const bool king_side = m.flag == MoveFlag::CastleKing;
    const Square king_to = make_square(king_side ? 6 : 2, rank_of(m.from));
    if (!chess960) return square_name(m.from) + square_name(king_to);
    const auto right = pos.side_to_move() == Color::White ? (king_side ? WhiteKingSide : WhiteQueenSide)
                                                          : (king_side ? BlackKingSide : BlackQueenSide);
    return square_name(m.from) + square_name(pos.castling_rook(right));
}

std::optional<Move> parse_uci(const Position& pos, std::string_view uci) {
    std::string wanted(uci);
    std::ranges::transform(wanted, wanted.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    MoveList legal;
    pos.generate(legal);
    for (const Move& m : legal)
        if (m.is_drop() ? wanted == std::format("{}@{}", static_cast<char>(std::tolower(piece_letter(m.dropped()))),
                                                 square_name(m.to))
                        : to_uci(m) == wanted)
            return m;
    // Track 13: a Chess960 position also accepts castling written as the
    // king's two-square move ("e1g1"), when no other move reads the same.
    if (pos.variant() == Variant::Chess960)
        for (const Move& m : legal)
            if ((m.flag == MoveFlag::CastleKing || m.flag == MoveFlag::CastleQueen) && to_uci(pos, m, false) == wanted)
                return m;
    return std::nullopt;
}

std::string to_san(const Position& pos, const Move& m) {
    const Piece piece = pos.at(m.from);
    std::string san;

    if (m.is_drop()) {  // track 13: "N@e4", "@e4" style is also common for pawns; we always name the piece
        san = std::format("{}@{}", piece_letter(m.dropped()), square_name(m.to));
    } else if (m.flag == MoveFlag::CastleKing) {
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
