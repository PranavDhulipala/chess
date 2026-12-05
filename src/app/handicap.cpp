#include "app/handicap.hpp"

#include <algorithm>
#include <array>
#include <sstream>

namespace chess {

namespace {

constexpr Square sq(int file, int rank) { return make_square(file, rank); }

// The giver's back rank (or pawn rank) square on `file`.
Square home(Color giver, int file, bool pawn = false) {
    const int rank = giver == Color::White ? (pawn ? 1 : 0) : (pawn ? 6 : 7);
    return sq(file, rank);
}

char fen_char(Piece p) {
    constexpr std::array<char, 7> Letters{'?', 'p', 'n', 'b', 'r', 'q', 'k'};
    const char c = Letters[static_cast<std::size_t>(p.type)];
    return p.color == Color::White ? static_cast<char>(c - 'a' + 'A') : c;
}

}  // namespace

std::string_view handicap_name(Handicap h) {
    switch (h) {
        case Handicap::None: return "No handicap";
        case Handicap::Queen: return "Queen odds";
        case Handicap::Rook: return "Rook odds";
        case Handicap::Knight: return "Knight odds";
        case Handicap::TwoPieces: return "Two knights odds";
        case Handicap::PawnAndMove: return "Pawn and move";
    }
    return "No handicap";
}

std::optional<Handicap> parse_handicap(std::string_view s) {
    if (s == "none" || s.empty()) return Handicap::None;
    if (s == "queen") return Handicap::Queen;
    if (s == "rook") return Handicap::Rook;
    if (s == "knight") return Handicap::Knight;
    if (s == "two-pieces" || s == "two-knights") return Handicap::TwoPieces;
    if (s == "pawn-and-move") return Handicap::PawnAndMove;
    return std::nullopt;
}

HandicapBuilder::HandicapBuilder(Color giver, Position start) : giver_(giver), start_(std::move(start)) {}

HandicapBuilder& HandicapBuilder::preset(Handicap h) {
    switch (h) {
        case Handicap::None: break;
        case Handicap::Queen: remove(home(giver_, 3)); break;
        case Handicap::Rook: remove(home(giver_, 0)); break;
        case Handicap::Knight: remove(home(giver_, 1)); break;
        case Handicap::TwoPieces:
            remove(home(giver_, 1));
            remove(home(giver_, 6));
            break;
        case Handicap::PawnAndMove:
            remove(home(giver_, 5, true));
            receiver_moves_first_ = true;
            break;
    }
    return *this;
}

HandicapBuilder& HandicapBuilder::remove(Square s) {
    if (std::ranges::find(removed_, s) == removed_.end()) removed_.push_back(s);
    return *this;
}

std::expected<Position, std::string> HandicapBuilder::build() const {
    // BEGIN SOLUTION(track13): Check each removed square (on the board, holds a piece, not a king); write the FEN without those pieces, keep only the castling rights whose king and rook are still home, set the side to move, and let from_fen judge legality.
    if (start_.variant() != Variant::Standard) return std::unexpected(std::string("handicaps are for standard chess"));
    std::array<Piece, 64> board{};
    for (Square s = 0; s < 64; ++s) board[static_cast<std::size_t>(s)] = start_.at(s);
    for (const Square s : removed_) {
        if (s < 0 || s >= 64) return std::unexpected(std::string("no such square"));
        const Piece p = board[static_cast<std::size_t>(s)];
        if (p.empty()) return std::unexpected("no piece on " + square_name(s));
        if (p.type == PieceType::King) return std::unexpected("the king on " + square_name(s) + " can't be removed");
        board[static_cast<std::size_t>(s)] = Piece{};
    }

    std::ostringstream fen;
    for (int rank = 7; rank >= 0; --rank) {
        int empty = 0;
        for (int file = 0; file < 8; ++file) {
            const Piece p = board[static_cast<std::size_t>(sq(file, rank))];
            if (p.empty()) {
                ++empty;
                continue;
            }
            if (empty) fen << empty, empty = 0;
            fen << fen_char(p);
        }
        if (empty) fen << empty;
        if (rank) fen << '/';
    }

    // The start position's other fields: side, castling, en passant, clocks.
    std::istringstream fields(start_.fen());
    std::string placement, side, castling, ep, halfmove = "0", fullmove = "1";
    fields >> placement >> side >> castling >> ep >> halfmove >> fullmove;

    const auto holds = [&](Square s, PieceType t, Color c) {
        const Piece p = board[static_cast<std::size_t>(s)];
        return p.type == t && p.color == c;
    };
    std::string rights;
    for (const char c : castling) {
        const Color color = (c >= 'A' && c <= 'Z') ? Color::White : Color::Black;
        const int rank = color == Color::White ? 0 : 7;
        const int rook_file = (c == 'K' || c == 'k') ? 7 : 0;
        if (c != '-' && holds(sq(4, rank), PieceType::King, color) && holds(sq(rook_file, rank), PieceType::Rook, color))
            rights += c;
    }
    if (rights.empty()) rights = "-";

    if (receiver_moves_first_) {
        side = giver_ == Color::White ? "b" : "w";
        ep = "-";
    }
    fen << ' ' << side << ' ' << rights << ' ' << ep << ' ' << halfmove << ' ' << fullmove;
    auto pos = Position::from_fen(fen.str());
    if (!pos) return std::unexpected("not a legal position: " + pos.error());
    return pos;
    // STUB return start_;
    // END SOLUTION
}

}  // namespace chess
