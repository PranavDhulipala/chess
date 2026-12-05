#include "core/position.hpp"

#include <algorithm>
#include <format>
#include <sstream>
#include <utility>

#include "core/bitboard.hpp"
#include "core/zobrist.hpp"
#include "core/validate.hpp"

namespace chess {

namespace {

constexpr std::array<PieceType, 4> PromotionTypes{PieceType::Queen, PieceType::Rook, PieceType::Bishop,
                                                  PieceType::Knight};

// Are two squares on one rank, file or diagonal?
constexpr bool aligned(Square a, Square b) {
    const int df = file_of(a) - file_of(b), dr = rank_of(a) - rank_of(b);
    return df == 0 || dr == 0 || df == dr || df == -dr;
}

constexpr std::size_t idx(Color c) { return static_cast<std::size_t>(c); }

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

// Does a move that is (or isn't) a capture belong in a GenType::T list?
// `if constexpr` picks one branch at compile time: the other branches are not
// even instantiated, so generate<Captures> has no runtime test at all.
template <GenType T>
constexpr bool wanted([[maybe_unused]] bool capture) {
    // BEGIN SOLUTION(track1): Captures keep captures, Quiets keep the rest, All keeps everything (if constexpr).
    if constexpr (T == GenType::Captures) return capture;
    else if constexpr (T == GenType::Quiets) return !capture;
    else return true;
    // STUB (void)capture;
    // STUB return true;
    // END SOLUTION
}

}  // namespace

// ---------------------------------------------------------------------------
// FEN
// ---------------------------------------------------------------------------

Position Position::start() { return *from_fen(StartFen); }

std::expected<Position, std::string> Position::from_fen(std::string_view fen) {
    return parse_fen(fen, Variant::Standard);
}

std::expected<Position, std::string> Position::parse_fen(std::string_view fen, Variant variant) {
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
        if (p.type == PieceType::King) {
            (p.color == Color::White ? white_kings : black_kings)++;
            pos.kings_[idx(p.color)] = s;
        }
        if (p.type == PieceType::Pawn && (rank_of(s) == 0 || rank_of(s) == 7))
            return std::unexpected("pawns cannot stand on the first or last rank");
    }
    if (white_kings != 1 || black_kings != 1) return std::unexpected("each side needs exactly one king");
    // Track 13: atomic has its own idea of check, and crazyhouse its own piece
    // counts; from_fen(fen, variant) checks those after this.
    if (variant != Variant::Atomic && pos.is_attacked(pos.king_square(~pos.side_), pos.side_))
        return std::unexpected("the side not to move is in check");
    if (variant != Variant::Crazyhouse)
        if (auto ok = check_position(pos); !ok) return std::unexpected(ok.error());  // track 3
    pos.key_ = pos.compute_hash();
    return pos;
}

std::string Position::fen() const {
    if (variant_ != Variant::Standard) [[unlikely]] return fen_variant(CastlingNotation::XFen);  // track 13
    std::string castling;
    if (castling_ == NoCastling) castling += '-';
    if (castling_ & WhiteKingSide) castling += 'K';
    if (castling_ & WhiteQueenSide) castling += 'Q';
    if (castling_ & BlackKingSide) castling += 'k';
    if (castling_ & BlackQueenSide) castling += 'q';
    return base_fen("", castling);
}

// The FEN with a given castling field; `placement_suffix` follows the piece
// placement (a crazyhouse pocket). Promoted pieces get a '~' (crazyhouse only).
std::string Position::base_fen(std::string_view placement_suffix, std::string_view castling) const {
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
            if (is_promoted(make_square(file, rank))) out += '~';
        }
        if (empty) out += static_cast<char>('0' + empty);
        if (rank > 0) out += '/';
    }
    out += placement_suffix;
    out += side_ == Color::White ? " w " : " b ";
    out += castling;
    out += std::format(" {} {} {}", en_passant_ == NoSquare ? "-" : square_name(en_passant_), halfmove_clock_,
                       fullmove_number_);
    return out;
}

// ---------------------------------------------------------------------------
// Hashing
// ---------------------------------------------------------------------------

std::uint64_t Position::compute_hash() const {
    if (variant_ != Variant::Standard) [[unlikely]] {  // track 13: the board part, plus the variant state
        Position base = *this;
        base.variant_ = Variant::Standard;
        return base.compute_hash() ^ variant_hash();
    }
    // BEGIN SOLUTION(track2): XOR together the keys of every piece, the side to move, castling and en passant.
    std::uint64_t key = 0;
    for (Square s = 0; s < 64; ++s)
        if (!at(s).empty()) key ^= zobrist::piece(at(s), s);
    if (side_ == Color::Black) key ^= zobrist::keys.black_to_move;
    key ^= zobrist::castling(castling_);
    key ^= zobrist::en_passant(en_passant_);
    return key;
    // STUB return 0;
    // END SOLUTION
}

void Position::put(Square s, Piece p) {
    square(s) = p;
    // BEGIN SOLUTION(track2): Incremental hash, part 1: XOR the piece's key in.
    key_ ^= zobrist::piece(p, s);
    // END SOLUTION
}

Piece Position::remove(Square s) {
    const Piece p = std::exchange(square(s), NoPiece);
    // BEGIN SOLUTION(track2): Incremental hash, part 2: XOR the piece's key out (XOR is its own inverse).
    key_ ^= zobrist::piece(p, s);
    // END SOLUTION
    return p;
}

// ---------------------------------------------------------------------------
// Attacks
// ---------------------------------------------------------------------------

bool Position::is_attacked(Square s, Color by) const {
    if (s == NoSquare) return false;
    const auto sq = static_cast<std::size_t>(s);
    auto any_of = [&](Bitboard from, PieceType t) {
        for (const Square f : from)
            if (at(f) == Piece{t, by}) return true;
        return false;
    };
    // A pawn of `by` attacks s if it stands where a pawn of the *other* color on s would attack.
    if (any_of(pawn_attacks_of(~by)[sq], PieceType::Pawn)) return true;
    if (any_of(KnightAttacks[sq], PieceType::Knight)) return true;
    if (any_of(KingAttacks[sq], PieceType::King)) return true;

    // Sliding pieces: walk outward until the first piece in each direction.
    const int f = file_of(s), r = rank_of(s);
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
// king is not attacked. Moves go into a fixed-capacity MoveList, so nothing
// here allocates. (Engines like Stockfish use bitboards to be faster still.)
// ---------------------------------------------------------------------------

template <GenType T>
void Position::generate_pseudo_legal(MoveList& out) const {
    const Color us = side_;
    // A target square: empty (quiet move) or an enemy piece (capture).
    auto add = [&](Square from, Square to) {
        const Piece target = at(to);
        if (target.empty() ? wanted<T>(false) : (target.color != us && wanted<T>(true))) out.push_back({from, to});
    };
    for (Square from = 0; from < 64; ++from) {
        const Piece p = at(from);
        if (p.empty() || p.color != us) continue;
        const int f = file_of(from), r = rank_of(from);
        const auto sq = static_cast<std::size_t>(from);

        // Bishop, rook, queen: slide until blocked; may capture the blocker.
        auto add_slides = [&](const auto& directions) {
            for (const auto [df, dr] : directions) {
                for (int nf = f + df, nr = r + dr; on_board(nf, nr); nf += df, nr += dr) {
                    const Square to = make_square(nf, nr);
                    add(from, to);
                    if (!at(to).empty()) break;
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
                if (wanted<T>(false) && at(make_square(f, r + dir)).empty()) {
                    add_pawn_move(make_square(f, r + dir));
                    const Square two = make_square(f, r + 2 * dir);
                    if (r == start_rank && at(two).empty())
                        out.push_back({from, two, PieceType::None, MoveFlag::DoublePush});
                }
                // Diagonal captures, including en passant.
                if (wanted<T>(true)) {
                    for (const Square to : pawn_attacks_of(us)[sq]) {
                        if (!at(to).empty() && at(to).color != us) add_pawn_move(to);
                        else if (to == en_passant_) out.push_back({from, to, PieceType::None, MoveFlag::EnPassant});
                    }
                }
                break;
            }
            case PieceType::Knight:
                for (const Square to : KnightAttacks[sq]) add(from, to);
                break;
            case PieceType::Bishop: add_slides(BishopDirections); break;
            case PieceType::Rook: add_slides(RookDirections); break;
            case PieceType::Queen:
                add_slides(RookDirections);
                add_slides(BishopDirections);
                break;
            case PieceType::King:
                for (const Square to : KingAttacks[sq]) add(from, to);
                generate_castling<T>(from, out);
                break;
            case PieceType::None: break;
        }
    }
}

template <GenType T>
void Position::generate_castling([[maybe_unused]] Square king_from, [[maybe_unused]] MoveList& out) const {
    if constexpr (T == GenType::Captures) {
        return;  // castling never captures
    } else {
        if (variant_ != Variant::Standard) [[unlikely]] return generate_castling_variant<T>(king_from, out);  // track 13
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
}

template <GenType T>
void Position::generate(MoveList& out) const {
    if (variant_ != Variant::Standard) [[unlikely]] return generate_variant<T>(out);  // track 13
    const std::size_t first = out.size();
    generate_pseudo_legal<T>(out);
    // BEGIN SOLUTION(track2): Keep only legal moves: on one scratch copy, do_move, test our king, undo_move; compact in place.
    Position scratch = *this;
    const Color us = side_;
    const Square king = king_square(us);
    const bool check = is_attacked(king, ~us);
    std::size_t kept = first;
    for (std::size_t i = first; i < out.size(); ++i) {
        const Move m = out[i];
        // Shortcut (found by profiling): when we're not in check, a move can only expose our
        // king if the piece stood on a line through the king (a pin), or is the king itself,
        // or is en passant (which removes two pieces from a rank). Most moves are none of those.
        if (!check && m.from != king && m.flag != MoveFlag::EnPassant && !aligned(m.from, king)) {
            out[kept++] = m;
            continue;
        }
        const UndoInfo undo = scratch.do_move(m);
        if (!scratch.is_attacked(scratch.king_square(us), ~us)) out[kept++] = m;
        scratch.undo_move(m, undo);
    }
    out.resize_down(kept);
    // STUB (void)first;
    // END SOLUTION
}

// The variant generator (position_variant.cpp) reuses the pseudo-legal one.
template void Position::generate_pseudo_legal<GenType::All>(MoveList&) const;
template void Position::generate_pseudo_legal<GenType::Captures>(MoveList&) const;
template void Position::generate_pseudo_legal<GenType::Quiets>(MoveList&) const;

template CHESS_CORE_TEMPLATE_EXPORT void Position::generate<GenType::All>(MoveList&) const;
template CHESS_CORE_TEMPLATE_EXPORT void Position::generate<GenType::Captures>(MoveList&) const;
template CHESS_CORE_TEMPLATE_EXPORT void Position::generate<GenType::Quiets>(MoveList&) const;

std::vector<Move> Position::legal_moves() const {
    MoveList list;
    generate(list);
    return {list.begin(), list.end()};
}

std::pmr::vector<Move> Position::legal_moves(std::pmr::memory_resource* resource) const {
    MoveList list;
    generate(list);
    return std::pmr::vector<Move>(list.begin(), list.end(), resource);
}

// ---------------------------------------------------------------------------
// Making and unmaking moves
// ---------------------------------------------------------------------------

UndoInfo Position::do_move(const Move& m) {
    if (variant_ != Variant::Standard) [[unlikely]] return do_move_variant(m);  // track 13
    UndoInfo undo{.captured = NoPiece, .castling = castling_, .en_passant = en_passant_,
                  .halfmove_clock = halfmove_clock_, .key = key_};
    const Piece moving = at(m.from);
    const Color us = moving.color;
    const int rank = rank_of(m.from);

    if (m.flag == MoveFlag::EnPassant) remove(make_square(file_of(m.to), rank));  // the pawn beside us
    else if (!at(m.to).empty()) undo.captured = remove(m.to);
    const bool capture = m.flag == MoveFlag::EnPassant || !undo.captured.empty();
    halfmove_clock_ = (moving.type == PieceType::Pawn || capture) ? 0 : halfmove_clock_ + 1;

    remove(m.from);
    put(m.to, m.flag == MoveFlag::Promotion ? Piece{m.promotion, us} : moving);
    if (moving.type == PieceType::King) kings_[idx(us)] = m.to;
    if (m.flag == MoveFlag::CastleKing) put(make_square(5, rank), remove(make_square(7, rank)));    // rook h -> f
    if (m.flag == MoveFlag::CastleQueen) put(make_square(3, rank), remove(make_square(0, rank)));   // rook a -> d

    // BEGIN SOLUTION(track2): Incremental hash, part 3: XOR out the old castling/en passant keys, XOR in the new ones and the side key.
    key_ ^= zobrist::castling(castling_) ^ zobrist::en_passant(en_passant_) ^ zobrist::keys.black_to_move;
    castling_ = static_cast<std::uint8_t>(castling_ & ~(rights_lost(m.from) | rights_lost(m.to)));
    // Record the en passant square only if an enemy pawn could actually use it.
    en_passant_ = NoSquare;
    if (m.flag == MoveFlag::DoublePush) {
        for (const int df : {-1, 1}) {
            const int nf = file_of(m.to) + df;
            if (on_board(nf, rank_of(m.to)) && at(make_square(nf, rank_of(m.to))) == Piece{PieceType::Pawn, ~us})
                en_passant_ = make_square(file_of(m.to), (rank_of(m.from) + rank_of(m.to)) / 2);
        }
    }
    key_ ^= zobrist::castling(castling_) ^ zobrist::en_passant(en_passant_);
    // STUB castling_ = static_cast<std::uint8_t>(castling_ & ~(rights_lost(m.from) | rights_lost(m.to)));
    // STUB en_passant_ = NoSquare;
    // STUB if (m.flag == MoveFlag::DoublePush) {
    // STUB     for (const int df : {-1, 1}) {
    // STUB         const int nf = file_of(m.to) + df;
    // STUB         if (on_board(nf, rank_of(m.to)) && at(make_square(nf, rank_of(m.to))) == Piece{PieceType::Pawn, ~us})
    // STUB             en_passant_ = make_square(file_of(m.to), (rank_of(m.from) + rank_of(m.to)) / 2);
    // STUB     }
    // STUB }
    // END SOLUTION

    if (side_ == Color::Black) ++fullmove_number_;
    side_ = ~side_;
    return undo;
}

void Position::undo_move(const Move& m, const UndoInfo& undo) {
    if (variant_ != Variant::Standard) [[unlikely]] return undo_move_variant(m, undo);  // track 13
    // BEGIN SOLUTION(track2): Take the move back exactly: pieces, king cache, rook, en passant pawn, then the saved state.
    side_ = ~side_;
    if (side_ == Color::Black) --fullmove_number_;
    const Color us = side_;
    const int rank = rank_of(m.from);

    const Piece moved = m.flag == MoveFlag::Promotion ? Piece{PieceType::Pawn, us} : at(m.to);
    square(m.from) = moved;
    square(m.to) = undo.captured;
    if (moved.type == PieceType::King) kings_[idx(us)] = m.from;
    switch (m.flag) {
        case MoveFlag::EnPassant: square(make_square(file_of(m.to), rank)) = Piece{PieceType::Pawn, ~us}; break;
        case MoveFlag::CastleKing: square(make_square(7, rank)) = std::exchange(square(make_square(5, rank)), NoPiece); break;
        case MoveFlag::CastleQueen: square(make_square(0, rank)) = std::exchange(square(make_square(3, rank)), NoPiece); break;
        case MoveFlag::Normal:
        case MoveFlag::DoublePush:
        case MoveFlag::Promotion:
        case MoveFlag::Drop: break;
    }
    castling_ = undo.castling;
    en_passant_ = undo.en_passant;
    halfmove_clock_ = undo.halfmove_clock;
    key_ = undo.key;  // restoring is cheaper than undoing the XORs
    // STUB (void)m; (void)undo;
    // END SOLUTION
}

UndoInfo Position::do_null_move() {
    UndoInfo undo{.captured = NoPiece, .castling = castling_, .en_passant = en_passant_,
                  .halfmove_clock = halfmove_clock_, .key = key_};
    key_ ^= zobrist::en_passant(en_passant_) ^ zobrist::keys.black_to_move;
    en_passant_ = NoSquare;
    ++halfmove_clock_;
    side_ = ~side_;
    return undo;
}

void Position::undo_null_move(const UndoInfo& undo) {
    side_ = ~side_;
    en_passant_ = undo.en_passant;
    halfmove_clock_ = undo.halfmove_clock;
    key_ = undo.key;
}

void Position::make_move(const Move& m) { (void)do_move(m); }

Position Position::after(const Move& m) const {
    Position next = *this;
    next.make_move(m);
    return next;
}

// ---------------------------------------------------------------------------
// Draw helpers
// ---------------------------------------------------------------------------

bool Position::insufficient_material() const {
    if (variant_ != Variant::Standard && variant_ != Variant::Chess960) [[unlikely]]
        return variant_insufficient_material();  // track 13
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
           en_passant_ == other.en_passant_ && (variant_ == Variant::Standard || same_variant_state(other));
}

}  // namespace chess
