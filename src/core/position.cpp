#include "core/position.hpp"

#include <algorithm>
#include <format>
#include <sstream>
#include <utility>

#include "core/validate.hpp"

namespace chess {

namespace {

// A step on the board as (file delta, rank delta).
struct Step {
    int df;
    int dr;
};

constexpr std::array<Step, 8> KnightSteps{{{1, 2}, {2, 1}, {2, -1}, {1, -2}, {-1, -2}, {-2, -1}, {-2, 1}, {-1, 2}}};
constexpr std::array<Step, 8> KingSteps{{{1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}, {1, -1}}};
constexpr std::array<Step, 4> RookDirections{{{1, 0}, {-1, 0}, {0, 1}, {0, -1}}};
constexpr std::array<Step, 4> BishopDirections{{{1, 1}, {1, -1}, {-1, 1}, {-1, -1}}};
constexpr std::array<PieceType, 4> PromotionTypes{PieceType::Queen, PieceType::Rook, PieceType::Bishop,
                                                  PieceType::Knight};

// Which castling rights disappear when a piece moves from (or is captured on) a square.
constexpr int rights_lost(Square s) {
    switch (s) {
        case 0: return WhiteQueenSide;                    // a1 rook
        case 4: return WhiteKingSide | WhiteQueenSide;    // e1 king
        case 7: return WhiteKingSide;                     // h1 rook
        case 56: return BlackQueenSide;                   // a8 rook
        case 60: return BlackKingSide | BlackQueenSide;   // e8 king
        case 63: return BlackKingSide;                    // h8 rook
        default: return NoCastling;
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// FEN
// ---------------------------------------------------------------------------

Position Position::start() { return *from_fen(StartFen); }

std::expected<Position, std::string> Position::from_fen(std::string_view fen) {
    if (auto ok = check_fen_text(fen); !ok) return std::unexpected(ok.error());  // track 3: limits first
    std::istringstream in{std::string(fen)};
    std::string placement, side, castling = "-", en_passant = "-";
    int halfmove = 0, fullmove = 1;
    if (!(in >> placement >> side)) return std::unexpected("FEN needs at least the piece placement and side to move");
    in >> castling >> en_passant >> halfmove >> fullmove;  // optional fields keep their defaults

    Position pos;
    int rank = 7, file = 0;
    for (const char c : placement) {
        if (c == '/') {
            if (file != 8) return std::unexpected(std::format("rank {} does not have 8 squares", rank + 1));
            if (--rank < 0) return std::unexpected("too many ranks");
            file = 0;
        } else if (c >= '1' && c <= '8') {
            file += c - '0';
            if (file > 8) return std::unexpected(std::format("rank {} has more than 8 squares", rank + 1));
        } else {
            const auto piece = piece_from_char(c);
            if (!piece) return std::unexpected(std::format("unknown piece letter '{}'", c));
            if (file > 7) return std::unexpected(std::format("rank {} has more than 8 squares", rank + 1));
            pos.square(make_square(file++, rank)) = *piece;
        }
    }
    if (rank != 0 || file != 8) return std::unexpected("piece placement must describe 8 ranks of 8 squares");

    if (side == "w") pos.side_ = Color::White;
    else if (side == "b") pos.side_ = Color::Black;
    else return std::unexpected(std::format("side to move must be 'w' or 'b', not '{}'", side));

    if (castling != "-") {
        for (const char c : castling) {
            switch (c) {
                case 'K': pos.castling_ |= WhiteKingSide; break;
                case 'Q': pos.castling_ |= WhiteQueenSide; break;
                case 'k': pos.castling_ |= BlackKingSide; break;
                case 'q': pos.castling_ |= BlackQueenSide; break;
                default: return std::unexpected(std::format("bad castling field '{}'", castling));
            }
        }
    }

    if (en_passant != "-") {
        const auto sq = parse_square(en_passant);
        if (!sq || (rank_of(*sq) != 2 && rank_of(*sq) != 5))
            return std::unexpected(std::format("bad en passant square '{}'", en_passant));
        pos.en_passant_ = *sq;
    }
    pos.halfmove_clock_ = std::max(0, halfmove);
    pos.fullmove_number_ = std::max(1, fullmove);

    // Sanity checks so the move generator never sees an impossible position.
    int white_kings = 0, black_kings = 0;
    for (Square s = 0; s < 64; ++s) {
        const Piece p = pos.at(s);
        if (p.type == PieceType::King) (p.color == Color::White ? white_kings : black_kings)++;
        if (p.type == PieceType::Pawn && (rank_of(s) == 0 || rank_of(s) == 7))
            return std::unexpected("pawns cannot stand on the first or last rank");
    }
    if (white_kings != 1 || black_kings != 1) return std::unexpected("each side needs exactly one king");
    if (pos.is_attacked(pos.king_square(~pos.side_), pos.side_))
        return std::unexpected("the side not to move is in check");
    if (auto ok = check_position(pos); !ok) return std::unexpected(ok.error());  // track 3
    return pos;
}

std::string Position::fen() const {
    std::string out;
    for (int rank = 7; rank >= 0; --rank) {
        int empty = 0;
        for (int file = 0; file < 8; ++file) {
            const Piece p = at(make_square(file, rank));
            if (p.empty()) {
                ++empty;
                continue;
            }
            if (empty) out += static_cast<char>('0' + std::exchange(empty, 0));
            out += to_char(p);
        }
        if (empty) out += static_cast<char>('0' + empty);
        if (rank > 0) out += '/';
    }
    out += side_ == Color::White ? " w " : " b ";
    if (castling_ == NoCastling) out += '-';
    if (castling_ & WhiteKingSide) out += 'K';
    if (castling_ & WhiteQueenSide) out += 'Q';
    if (castling_ & BlackKingSide) out += 'k';
    if (castling_ & BlackQueenSide) out += 'q';
    out += std::format(" {} {} {}", en_passant_ == NoSquare ? "-" : square_name(en_passant_), halfmove_clock_,
                       fullmove_number_);
    return out;
}

// ---------------------------------------------------------------------------
// Attacks
// ---------------------------------------------------------------------------

Square Position::king_square(Color c) const {
    for (Square s = 0; s < 64; ++s)
        if (at(s) == Piece{PieceType::King, c}) return s;
    return NoSquare;
}

bool Position::is_attacked(Square s, Color by) const {
    if (s == NoSquare) return false;
    const int f = file_of(s), r = rank_of(s);
    auto piece_at = [&](int df, int dr) {
        return on_board(f + df, r + dr) ? at(make_square(f + df, r + dr)) : NoPiece;
    };
    auto is = [&](Piece p, PieceType t) { return p.type == t && p.color == by; };

    // A white pawn attacks diagonally upward, so it would sit one rank *below* s.
    const int pawn_dr = by == Color::White ? -1 : 1;
    if (is(piece_at(-1, pawn_dr), PieceType::Pawn) || is(piece_at(1, pawn_dr), PieceType::Pawn)) return true;

    for (const auto [df, dr] : KnightSteps)
        if (is(piece_at(df, dr), PieceType::Knight)) return true;
    for (const auto [df, dr] : KingSteps)
        if (is(piece_at(df, dr), PieceType::King)) return true;

    // Sliding pieces: walk outward until the first piece in each direction.
    auto slider_hits = [&](const auto& directions, PieceType slider) {
        for (const auto [df, dr] : directions) {
            for (int nf = f + df, nr = r + dr; on_board(nf, nr); nf += df, nr += dr) {
                const Piece p = at(make_square(nf, nr));
                if (p.empty()) continue;
                if (p.color == by && (p.type == slider || p.type == PieceType::Queen)) return true;
                break;  // blocked
            }
        }
        return false;
    };
    return slider_hits(RookDirections, PieceType::Rook) || slider_hits(BishopDirections, PieceType::Bishop);
}

// ---------------------------------------------------------------------------
// Move generation
//
// Approach: generate "pseudo-legal" moves (moves that follow how pieces move,
// but may leave our own king in check), then keep only those after which our
// king is not attacked. Simple and reliable; fast enough for a GUI and for
// perft tests. (Engines like Stockfish use bitboards to be ~100x faster.)
// ---------------------------------------------------------------------------

void Position::generate_pseudo_legal(std::vector<Move>& out) const {
    const Color us = side_;
    for (Square from = 0; from < 64; ++from) {
        const Piece p = at(from);
        if (p.empty() || p.color != us) continue;
        const int f = file_of(from), r = rank_of(from);

        // Knight and king: a fixed set of one-jump targets.
        auto add_steps = [&](const auto& steps) {
            for (const auto [df, dr] : steps) {
                if (!on_board(f + df, r + dr)) continue;
                const Square to = make_square(f + df, r + dr);
                if (at(to).empty() || at(to).color != us) out.push_back({from, to});
            }
        };
        // Bishop, rook, queen: slide until blocked; may capture the blocker.
        auto add_slides = [&](const auto& directions) {
            for (const auto [df, dr] : directions) {
                for (int nf = f + df, nr = r + dr; on_board(nf, nr); nf += df, nr += dr) {
                    const Square to = make_square(nf, nr);
                    if (at(to).empty()) {
                        out.push_back({from, to});
                        continue;
                    }
                    if (at(to).color != us) out.push_back({from, to});
                    break;
                }
            }
        };

        switch (p.type) {
            case PieceType::Pawn: {
                const int dir = us == Color::White ? 1 : -1;
                const int start_rank = us == Color::White ? 1 : 6;
                const int last_rank = us == Color::White ? 7 : 0;
                auto add_pawn_move = [&](Square to) {
                    if (rank_of(to) == last_rank) {
                        for (const PieceType t : PromotionTypes) out.push_back({from, to, t, MoveFlag::Promotion});
                    } else {
                        out.push_back({from, to});
                    }
                };
                // Forward: one square, or two from the starting rank.
                if (on_board(f, r + dir) && at(make_square(f, r + dir)).empty()) {
                    add_pawn_move(make_square(f, r + dir));
                    const Square two = make_square(f, r + 2 * dir);
                    if (r == start_rank && at(two).empty())
                        out.push_back({from, two, PieceType::None, MoveFlag::DoublePush});
                }
                // Diagonal captures, including en passant.
                for (const int df : {-1, 1}) {
                    if (!on_board(f + df, r + dir)) continue;
                    const Square to = make_square(f + df, r + dir);
                    if (!at(to).empty() && at(to).color != us) add_pawn_move(to);
                    else if (at(to).empty() && to == en_passant_)
                        out.push_back({from, to, PieceType::None, MoveFlag::EnPassant});
                }
                break;
            }
            case PieceType::Knight: add_steps(KnightSteps); break;
            case PieceType::Bishop: add_slides(BishopDirections); break;
            case PieceType::Rook: add_slides(RookDirections); break;
            case PieceType::Queen:
                add_slides(RookDirections);
                add_slides(BishopDirections);
                break;
            case PieceType::King:
                add_steps(KingSteps);
                generate_castling(from, out);
                break;
            case PieceType::None: break;
        }
    }
}

void Position::generate_castling(Square king_from, std::vector<Move>& out) const {
    const Color us = side_, them = ~side_;
    const int rank = us == Color::White ? 0 : 7;
    if (king_from != make_square(4, rank) || is_attacked(king_from, them)) return;

    auto empty = [&](int file) { return at(make_square(file, rank)).empty(); };
    auto safe = [&](int file) { return !is_attacked(make_square(file, rank), them); };
    auto our_rook = [&](int file) { return at(make_square(file, rank)) == Piece{PieceType::Rook, us}; };

    const int king_side = us == Color::White ? WhiteKingSide : BlackKingSide;
    const int queen_side = us == Color::White ? WhiteQueenSide : BlackQueenSide;

    // The king may not pass through or land on an attacked square.
    if ((castling_ & king_side) && our_rook(7) && empty(5) && empty(6) && safe(5) && safe(6))
        out.push_back({king_from, make_square(6, rank), PieceType::None, MoveFlag::CastleKing});
    if ((castling_ & queen_side) && our_rook(0) && empty(1) && empty(2) && empty(3) && safe(3) && safe(2))
        out.push_back({king_from, make_square(2, rank), PieceType::None, MoveFlag::CastleQueen});
}

std::vector<Move> Position::legal_moves() const {
    std::vector<Move> moves;
    moves.reserve(64);
    generate_pseudo_legal(moves);
    const Color us = side_;
    std::erase_if(moves, [&](const Move& m) {
        const Position next = after(m);
        return next.is_attacked(next.king_square(us), ~us);  // would leave our king in check
    });
    return moves;
}

// ---------------------------------------------------------------------------
// Making moves
// ---------------------------------------------------------------------------

void Position::make_move(const Move& m) {
    const Piece moving = at(m.from);
    const bool capture = !at(m.to).empty() || m.flag == MoveFlag::EnPassant;
    halfmove_clock_ = (moving.type == PieceType::Pawn || capture) ? 0 : halfmove_clock_ + 1;

    square(m.to) = moving;
    square(m.from) = NoPiece;

    const int rank = rank_of(m.from);
    switch (m.flag) {
        case MoveFlag::EnPassant:  // the captured pawn is beside us, not on the target square
            square(make_square(file_of(m.to), rank)) = NoPiece;
            break;
        case MoveFlag::CastleKing:  // rook h -> f
            square(make_square(5, rank)) = std::exchange(square(make_square(7, rank)), NoPiece);
            break;
        case MoveFlag::CastleQueen:  // rook a -> d
            square(make_square(3, rank)) = std::exchange(square(make_square(0, rank)), NoPiece);
            break;
        case MoveFlag::Promotion:
            square(m.to) = Piece{m.promotion, moving.color};
            break;
        case MoveFlag::Normal:
        case MoveFlag::DoublePush: break;
    }

    castling_ = static_cast<std::uint8_t>(castling_ & ~(rights_lost(m.from) | rights_lost(m.to)));

    // Record the en passant square only if an enemy pawn could actually use it.
    en_passant_ = NoSquare;
    if (m.flag == MoveFlag::DoublePush) {
        for (const int df : {-1, 1}) {
            const int nf = file_of(m.to) + df;
            if (on_board(nf, rank_of(m.to)) &&
                at(make_square(nf, rank_of(m.to))) == Piece{PieceType::Pawn, ~moving.color})
                en_passant_ = make_square(file_of(m.to), (rank_of(m.from) + rank_of(m.to)) / 2);
        }
    }

    if (side_ == Color::Black) ++fullmove_number_;
    side_ = ~side_;
}

Position Position::after(const Move& m) const {
    Position next = *this;
    next.make_move(m);
    return next;
}

// ---------------------------------------------------------------------------
// Draw helpers
// ---------------------------------------------------------------------------

bool Position::insufficient_material() const {
    int minors = 0;
    bool has_knight = false;
    std::array<int, 2> bishops_on_color{};  // light / dark squares
    for (Square s = 0; s < 64; ++s) {
        switch (at(s).type) {
            case PieceType::None:
            case PieceType::King: break;
            case PieceType::Knight:
                ++minors;
                has_knight = true;
                break;
            case PieceType::Bishop:
                ++minors;
                ++bishops_on_color[static_cast<std::size_t>((file_of(s) + rank_of(s)) % 2)];
                break;
            default: return false;  // a pawn, rook or queen can always mate
        }
    }
    if (minors <= 1) return true;  // K vs K, K+N vs K, K+B vs K
    // Only bishops, all on the same square color: no mate possible.
    return !has_knight && (bishops_on_color[0] == 0 || bishops_on_color[1] == 0);
}

bool Position::same_position(const Position& other) const {
    return board_ == other.board_ && side_ == other.side_ && castling_ == other.castling_ &&
           en_passant_ == other.en_passant_;
}

}  // namespace chess
