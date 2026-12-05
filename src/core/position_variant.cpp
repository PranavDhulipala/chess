// Track 13: the rules of the chess variants.
//
// Everything here is reached only when Position::variant_ is not Standard:
// generate(), do_move(), undo_move(), in_check(), fen(), compute_hash() and
// a few others test that byte first and jump here. So this file may be
// simple and a little slower; standard chess never runs it.
//
// The variants share one move generator (the standard pseudo-legal one, plus
// castling with the rook on any file and crazyhouse drops) and one legality
// filter (make the move, look at our king, take it back). What differs is in
// do_move_variant: drops and pockets, explosions, check counting.

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/bitboard.hpp"
#include "core/position.hpp"
#include "core/validate.hpp"
#include "core/zobrist.hpp"

namespace chess {

namespace {

constexpr std::size_t idx(Color c) { return static_cast<std::size_t>(c); }
constexpr std::size_t tidx(PieceType t) { return static_cast<std::size_t>(t); }

// Castling rights as array indices: WK 0, WQ 1, BK 2, BQ 3 (bit i of the rights).
constexpr std::size_t right_index(Color c, bool king_side) { return (c == Color::White ? 0 : 2) + (king_side ? 0 : 1); }
constexpr int right_flag(std::size_t i) { return 1 << i; }
constexpr int color_rights(Color c) {
    return c == Color::White ? (WhiteKingSide | WhiteQueenSide) : (BlackKingSide | BlackQueenSide);
}

constexpr bool aligned(Square a, Square b) {
    const int df = file_of(a) - file_of(b), dr = rank_of(a) - rank_of(b);
    return df == 0 || dr == 0 || df == dr || df == -dr;
}

// Zobrist keys for the variant state, from the same generator as the board
// keys but another seed. Index 0 of every table is 0, so a standard-looking
// state (no checks, empty pockets) adds nothing; the variant's own key keeps
// a variant position from sharing a hash with the same standard position.
struct VariantKeys {
    std::array<std::uint64_t, 6> variant{};
    std::array<std::array<std::uint64_t, 4>, 2> checks{};                   // [color][checks given]
    std::array<std::array<std::array<std::uint64_t, 33>, 6>, 2> pocket{};   // [color][type][count]
};

consteval VariantKeys make_variant_keys(std::uint64_t seed) {
    VariantKeys k;
    for (std::size_t v = 1; v < k.variant.size(); ++v) k.variant[v] = zobrist::splitmix64(seed);
    for (auto& side : k.checks)
        for (std::size_t n = 1; n < side.size(); ++n) side[n] = zobrist::splitmix64(seed);
    for (auto& side : k.pocket)
        for (auto& type : side)
            for (std::size_t n = 1; n < type.size(); ++n) type[n] = zobrist::splitmix64(seed);
    return k;
}

inline constexpr VariantKeys variant_keys = make_variant_keys(0x13A7'0F'C4E55ULL);

std::uint64_t checks_key(Color c, int n) {
    return variant_keys.checks[idx(c)][static_cast<std::size_t>(std::clamp(n, 0, 3))];
}
std::uint64_t pocket_key(Color c, PieceType t, int n) {
    return variant_keys.pocket[idx(c)][tidx(t)][static_cast<std::size_t>(std::clamp(n, 0, 32))];
}

// Atomic undo record: the 8 neighbours of the capture square, 4 bits each
// (piece type in bits 0..2, color in bit 3; 0 = nothing exploded there).
constexpr std::uint32_t nibble(Piece p) {
    return static_cast<std::uint32_t>(std::to_underlying(p.type)) | (p.color == Color::Black ? 8u : 0u);
}
constexpr Piece from_nibble(std::uint32_t n) {
    return Piece{static_cast<PieceType>(n & 7), (n & 8) ? Color::Black : Color::White};
}

std::vector<std::string_view> split_fields(std::string_view text) {
    std::vector<std::string_view> fields;
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
        const std::size_t start = i;
        while (i < text.size() && !std::isspace(static_cast<unsigned char>(text[i]))) ++i;
        if (i > start) fields.push_back(text.substr(start, i - start));
    }
    return fields;
}

bool is_digit03(char c) { return c >= '0' && c <= '3'; }

}  // namespace

// ---------------------------------------------------------------------------
// Names
// ---------------------------------------------------------------------------

std::string_view variant_id(Variant v) {
    switch (v) {
        case Variant::Standard: return "chess";
        case Variant::Chess960: return "chess960";
        case Variant::KingOfTheHill: return "kingofthehill";
        case Variant::ThreeCheck: return "3check";
        case Variant::Atomic: return "atomic";
        case Variant::Crazyhouse: return "crazyhouse";
    }
    return "chess";
}

std::string_view variant_name(Variant v) {
    switch (v) {
        case Variant::Standard: return "Standard";
        case Variant::Chess960: return "Chess960";
        case Variant::KingOfTheHill: return "King of the Hill";
        case Variant::ThreeCheck: return "Three-check";
        case Variant::Atomic: return "Atomic";
        case Variant::Crazyhouse: return "Crazyhouse";
    }
    return "Standard";
}

std::optional<Variant> parse_variant(std::string_view text) {
    std::string key;
    for (const char c : text)
        if (std::isalnum(static_cast<unsigned char>(c))) key += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (key == "chess" || key == "standard" || key == "normal") return Variant::Standard;
    if (key == "chess960" || key == "960" || key == "fischerandom" || key == "fischerrandom") return Variant::Chess960;
    if (key == "kingofthehill" || key == "koth") return Variant::KingOfTheHill;
    if (key == "3check" || key == "threecheck") return Variant::ThreeCheck;
    if (key == "atomic") return Variant::Atomic;
    if (key == "crazyhouse" || key == "zh") return Variant::Crazyhouse;
    return std::nullopt;
}

std::string_view to_string(VariantEnd e) {
    switch (e) {
        case VariantEnd::None: return "";
        case VariantEnd::KingOfTheHill: return "king of the hill";
        case VariantEnd::ThreeChecks: return "three checks";
        case VariantEnd::KingExploded: return "king exploded";
    }
    return "";
}

// ---------------------------------------------------------------------------
// FEN
// ---------------------------------------------------------------------------

Position Position::start(Variant variant) { return *from_fen(StartFen, variant); }

Position Position::chess960_start(int index) {
    index = std::clamp(index, 0, 959);
    // Scharnagl numbering: the bishops, then the queen, then the knights
    // (one of 10 ways to place two knights on 5 squares), and R K R in the
    // three squares left. Number 518 is RNBQKBNR.
    std::array<char, 8> rank{};
    int n = index;
    rank[static_cast<std::size_t>(2 * (n % 4) + 1)] = 'B';  // light-squared bishop: b, d, f or h
    n /= 4;
    rank[static_cast<std::size_t>(2 * (n % 4))] = 'B';      // dark-squared bishop: a, c, e or g
    n /= 4;
    auto place_in_empty = [&rank](int k, char piece) {
        for (std::size_t f = 0; f < 8; ++f)
            if (rank[f] == 0 && k-- == 0) {
                rank[f] = piece;
                return;
            }
    };
    place_in_empty(n % 6, 'Q');
    n /= 6;
    constexpr std::array<std::pair<int, int>, 10> knights{
        {{0, 1}, {0, 2}, {0, 3}, {0, 4}, {1, 2}, {1, 3}, {1, 4}, {2, 3}, {2, 4}, {3, 4}}};
    const auto [k1, k2] = knights[static_cast<std::size_t>(n)];
    place_in_empty(k2, 'N');  // the later one first, so the earlier index still counts the same squares
    place_in_empty(k1, 'N');
    place_in_empty(0, 'R');
    place_in_empty(0, 'K');
    place_in_empty(0, 'R');

    std::string white(rank.begin(), rank.end()), black;
    for (const char c : white) black += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return *from_fen(std::format("{}/pppppppp/8/8/8/8/PPPPPPPP/{} w KQkq - 0 1", black, white), Variant::Chess960);
}

Square Position::castling_rook(CastlingRights right) const {
    for (std::size_t i = 0; i < 4; ++i)
        if (right == right_flag(i)) return castle_rook_[i];
    return NoSquare;
}

std::expected<Position, std::string> Position::from_fen(std::string_view fen, Variant variant) {
    if (variant == Variant::Standard) return from_fen(fen);
    if (fen.size() > 2 * MaxFenLength) return std::unexpected("FEN is too long");  // the rest is checked below
    const auto fields = split_fields(fen);
    if (fields.size() < 2) return std::unexpected("FEN needs at least the piece placement and side to move");

    // Crazyhouse: cut the pocket ("[QNp]" or a 9th rank) and the '~' marks out of the placement.
    std::string placement(fields[0]), pocket_text;
    std::vector<Square> promoted;
    if (variant == Variant::Crazyhouse) {
        if (const auto open = placement.find('['); open != std::string::npos) {
            if (placement.back() != ']') return std::unexpected("crazyhouse pocket must end with ']'");
            pocket_text = placement.substr(open + 1, placement.size() - open - 2);
            placement.resize(open);
        } else if (std::ranges::count(placement, '/') == 8) {
            const auto slash = placement.rfind('/');
            pocket_text = placement.substr(slash + 1);
            placement.resize(slash);
        }
        std::string clean;
        int rank = 7, file = 0;
        for (const char c : placement) {
            if (c == '~') {
                if (file == 0) return std::unexpected("'~' must follow a piece");
                promoted.push_back(make_square(file - 1, rank));
                continue;
            }
            if (c == '/') --rank, file = 0;
            else if (c >= '1' && c <= '8') file += c - '0';
            else ++file;
            clean += c;
        }
        placement = std::move(clean);
    }

    // Three-check: "+W+B" (checks given, last field) or "W+B" (checks remaining).
    std::array<int, 2> checks{};
    std::string castling_text = "-";
    std::vector<std::string> rest;  // the standard fields after the placement
    for (std::size_t i = 1; i < fields.size(); ++i) {
        const std::string_view f = fields[i];
        if (variant == Variant::ThreeCheck && f.size() == 4 && f[0] == '+' && is_digit03(f[1]) && f[2] == '+' &&
            is_digit03(f[3])) {
            checks = {f[1] - '0', f[3] - '0'};
            continue;
        }
        if (variant == Variant::ThreeCheck && f.size() == 3 && is_digit03(f[0]) && f[1] == '+' && is_digit03(f[2])) {
            checks = {3 - (f[0] - '0'), 3 - (f[2] - '0')};
            continue;
        }
        rest.emplace_back(f);
    }
    if (variant == Variant::Chess960 && rest.size() >= 2) castling_text = std::exchange(rest[1], "-");

    std::string clean_fen = placement;
    for (const auto& f : rest) clean_fen += ' ' + f;
    auto parsed = parse_fen(clean_fen, variant);
    if (!parsed) return std::unexpected(parsed.error());
    Position pos = std::move(*parsed);
    pos.variant_ = variant;

    // BEGIN SOLUTION(track13): Chess960 castling field: K/Q = the outermost rook on that side of the king (X-FEN), a file letter = the rook on that file (Shredder-FEN). Set castling_ and castle_rook_.
    if (variant == Variant::Chess960 && castling_text != "-") {
        for (const char c : castling_text) {
            const auto u = static_cast<unsigned char>(c);
            const Color color = std::isupper(u) ? Color::White : Color::Black;
            const int rank = color == Color::White ? 0 : 7;
            const Square king = pos.king_square(color);
            if (rank_of(king) != rank) return std::unexpected(std::format("castling '{}' needs the king on its back rank", c));
            const int king_file = file_of(king);
            const Piece rook{PieceType::Rook, color};
            const char lc = static_cast<char>(std::tolower(u));
            int rook_file = -1;
            if (lc == 'k') {
                for (int f = 7; f > king_file && rook_file < 0; --f)
                    if (pos.at(make_square(f, rank)) == rook) rook_file = f;
            } else if (lc == 'q') {
                for (int f = 0; f < king_file && rook_file < 0; ++f)
                    if (pos.at(make_square(f, rank)) == rook) rook_file = f;
            } else if (lc >= 'a' && lc <= 'h' && lc - 'a' != king_file) {
                if (pos.at(make_square(lc - 'a', rank)) == rook) rook_file = lc - 'a';
            }
            if (rook_file < 0) return std::unexpected(std::format("castling '{}' has no rook to castle with", c));
            const std::size_t i = right_index(color, rook_file > king_file);
            pos.castling_ |= static_cast<std::uint8_t>(right_flag(i));
            pos.castle_rook_[i] = static_cast<std::int8_t>(make_square(rook_file, rank));
        }
    }
    // STUB (void)castling_text;
    // END SOLUTION

    // Pockets and promoted pieces.
    for (const char c : pocket_text) {
        const auto piece = piece_from_char(c);
        if (!piece || piece->type == PieceType::King) return std::unexpected(std::format("bad pocket piece '{}'", c));
        if (++pos.pocket_[idx(piece->color)][tidx(piece->type)] > 32) return std::unexpected("too many pieces in a pocket");
    }
    for (const Square s : promoted) {
        const Piece p = pos.at(s);
        if (p.empty() || p.type == PieceType::Pawn || p.type == PieceType::King)
            return std::unexpected(std::format("'~' on {} must mark a promoted piece", square_name(s)));
        pos.promoted_ |= std::uint64_t{1} << s;
    }
    pos.checks_ = {static_cast<std::uint8_t>(checks[0]), static_cast<std::uint8_t>(checks[1])};

    // What parse_fen left to us.
    if (variant == Variant::Atomic && !pos.kings_touch() && pos.is_attacked(pos.king_square(~pos.side_), pos.side_))
        return std::unexpected("the side not to move is in check");
    if (variant == Variant::Crazyhouse) {
        int total = 0;
        for (Square s = 0; s < 64; ++s) total += pos.at(s).empty() ? 0 : 1;
        for (const auto& side : pos.pocket_)
            for (const auto n : side) total += n;
        if (total > 32) return std::unexpected("more than 32 pieces on the board and in the pockets");
        for (std::size_t i = 0; i < 4; ++i) {
            if (!(pos.castling_ & right_flag(i))) continue;
            const Color c = i < 2 ? Color::White : Color::Black;
            if (pos.at(make_square(4, c == Color::White ? 0 : 7)) != Piece{PieceType::King, c} ||
                pos.at(pos.castle_rook_[i]) != Piece{PieceType::Rook, c})
                return std::unexpected("a castling right needs its king and rook on their starting squares");
        }
        // The en passant check of check_position (which crazyhouse skips for its piece counts).
        if (const Square ep = pos.en_passant_; ep != NoSquare) {
            const int forward = pos.side_ == Color::White ? 8 : -8;
            if (rank_of(ep) != (pos.side_ == Color::White ? 5 : 2) || !pos.at(ep).empty() || !pos.at(ep + forward).empty() ||
                pos.at(ep - forward) != Piece{PieceType::Pawn, ~pos.side_})
                return std::unexpected(std::format("en passant square {} does not follow a double pawn push", square_name(ep)));
        }
    }
    pos.key_ = pos.compute_hash();
    return pos;
}

std::string Position::fen(CastlingNotation notation) const {
    if (variant_ == Variant::Standard) return fen();
    return fen_variant(notation);
}

std::string Position::fen_variant(CastlingNotation notation) const {
    std::string castling;
    for (std::size_t i = 0; i < 4; ++i) {
        if (!(castling_ & right_flag(i))) continue;
        const Color c = i < 2 ? Color::White : Color::Black;
        const bool king_side = (i % 2) == 0;
        char letter = king_side ? 'k' : 'q';
        if (variant_ == Variant::Chess960) {
            const Square rook = castle_rook_[i];
            bool outermost = true;  // no other rook of ours between this one and the edge
            const int step = king_side ? 1 : -1;
            for (int f = file_of(rook) + step; f >= 0 && f < 8; f += step)
                if (at(make_square(f, rank_of(rook))) == Piece{PieceType::Rook, c}) outermost = false;
            if (notation == CastlingNotation::Shredder || !outermost) letter = static_cast<char>('a' + file_of(rook));
        }
        castling += c == Color::White ? static_cast<char>(std::toupper(static_cast<unsigned char>(letter))) : letter;
    }
    if (castling.empty()) castling = "-";

    std::string pocket;
    if (variant_ == Variant::Crazyhouse) {
        pocket = "[";
        for (const Color c : {Color::White, Color::Black})
            for (const PieceType t : {PieceType::Queen, PieceType::Rook, PieceType::Bishop, PieceType::Knight, PieceType::Pawn})
                pocket.append(static_cast<std::size_t>(this->pocket(c, t)), to_char(Piece{t, c}));
        pocket += ']';
    }
    std::string out = base_fen(pocket, castling);
    if (variant_ == Variant::ThreeCheck) out += std::format(" +{}+{}", checks_[0], checks_[1]);
    return out;
}

// ---------------------------------------------------------------------------
// Hashing and state
// ---------------------------------------------------------------------------

std::uint64_t Position::variant_hash() const {
    std::uint64_t key = variant_keys.variant[static_cast<std::size_t>(variant_)];
    for (const Color c : {Color::White, Color::Black}) {
        key ^= checks_key(c, checks_[idx(c)]);
        for (std::size_t t = 1; t < 6; ++t) key ^= pocket_key(c, static_cast<PieceType>(t), pocket_[idx(c)][t]);
    }
    return key;
}

void Position::pocket_add(Color c, PieceType t, int delta) {
    auto& n = pocket_[idx(c)][tidx(t)];
    key_ ^= pocket_key(c, t, n);
    n = static_cast<std::uint8_t>(n + delta);
    key_ ^= pocket_key(c, t, n);
}

void Position::lose_castling_on(Square s) {
    for (std::size_t i = 0; i < 4; ++i)
        if ((castling_ & right_flag(i)) && castle_rook_[i] == s) castling_ &= static_cast<std::uint8_t>(~right_flag(i));
}

bool Position::same_variant_state(const Position& other) const {
    return variant_ == other.variant_ && checks_ == other.checks_ && pocket_ == other.pocket_ &&
           promoted_ == other.promoted_;
}

bool Position::variant_insufficient_material() const {
    bool only_kings = true;
    for (Square s = 0; s < 64; ++s)
        if (!at(s).empty() && at(s).type != PieceType::King) only_kings = false;
    switch (variant_) {
        case Variant::KingOfTheHill: return false;  // a bare king can still walk to the hill
        case Variant::Crazyhouse:
            for (const auto& side : pocket_)
                for (const auto n : side)
                    if (n) return false;
            return only_kings;
        default: return only_kings;  // three-check and atomic: bare kings can't check or explode anything
    }
}

VariantEnd Position::variant_end(Color* winner) const {
    auto won = [winner](Color c, VariantEnd why) {
        if (winner) *winner = c;
        return why;
    };
    switch (variant_) {
        case Variant::KingOfTheHill:
            for (const Color c : {~side_, side_})
                if (king_square(c) != NoSquare && ((HillSquares >> king_square(c)) & 1)) return won(c, VariantEnd::KingOfTheHill);
            break;
        case Variant::ThreeCheck:
            for (const Color c : {~side_, side_})
                if (checks_[idx(c)] >= 3) return won(c, VariantEnd::ThreeChecks);
            break;
        case Variant::Atomic:
            for (const Color c : {side_, ~side_})
                if (king_square(c) == NoSquare) return won(~c, VariantEnd::KingExploded);
            break;
        case Variant::Standard:
        case Variant::Chess960:
        case Variant::Crazyhouse: break;
    }
    return VariantEnd::None;
}

// ---------------------------------------------------------------------------
// Check and legality
// ---------------------------------------------------------------------------

bool Position::kings_touch() const {
    const Square a = king_square(Color::White), b = king_square(Color::Black);
    return a != NoSquare && b != NoSquare && KingAttacks[static_cast<std::size_t>(a)].contains(b);
}

bool Position::atomic_in_check() const {
    // A king next to the enemy king can't be taken: the capture would blow up
    // the capturer's own king. And with no enemy king, nothing gives check.
    const Square ours = king_square(side_);
    if (ours == NoSquare || king_square(~side_) == NoSquare || kings_touch()) return false;
    return is_attacked(ours, ~side_);
}

// After `us` made a move (so it's the opponent's turn): may that move stand?
bool Position::legal_after_variant_move(Color us) const {
    const Square ours = king_square(us);
    if (variant_ != Variant::Atomic) return !is_attacked(ours, ~us);
    // BEGIN SOLUTION(track13): Atomic legality: our king must survive; blowing up the enemy king wins even from check; touching kings are never in check.
    if (ours == NoSquare) return false;                     // we blew up our own king
    if (king_square(~us) == NoSquare) return true;           // we blew up theirs: that wins, check or not
    if (kings_touch()) return true;
    return !is_attacked(ours, ~us);
    // STUB return ours != NoSquare && !is_attacked(ours, ~us);
    // END SOLUTION
}

// ---------------------------------------------------------------------------
// Move generation
// ---------------------------------------------------------------------------

template <GenType T>
void Position::generate_castling_variant(Square king_from, MoveList& out) const {
    const Color us = side_, them = ~side_;
    const int rank = us == Color::White ? 0 : 7;
    if (rank_of(king_from) != rank || !(castling_ & color_rights(us)) || in_check()) return;

    // BEGIN SOLUTION(track13): Castling with king and rook on any files (Chess960): both paths clear except for the two pieces, no square the king crosses or lands on attacked. 960 encodes the move king-takes-rook.
    // Atomic: a square next to the enemy king counts as safe (kings can't take each other there).
    auto attacked = [&](Square s) {
        if (variant_ == Variant::Atomic && king_square(them) != NoSquare &&
            KingAttacks[static_cast<std::size_t>(king_square(them))].contains(s))
            return false;
        return is_attacked(s, them);
    };
    for (const bool king_side : {true, false}) {
        const std::size_t i = right_index(us, king_side);
        if (!(castling_ & right_flag(i))) continue;
        const Square rook_from = castle_rook_[i];
        if (at(rook_from) != Piece{PieceType::Rook, us}) continue;
        const Square king_to = make_square(king_side ? 6 : 2, rank);
        const Square rook_to = make_square(king_side ? 5 : 3, rank);

        // Every square between the start and the end of both paths must be
        // empty, apart from the king and the castling rook themselves.
        auto path_clear = [&](Square a, Square b) {
            for (Square s = std::min(a, b); s <= std::max(a, b); ++s)
                if (s != king_from && s != rook_from && !at(s).empty()) return false;
            return true;
        };
        if (!path_clear(king_from, king_to) || !path_clear(rook_from, rook_to)) continue;

        // The king may not pass through or land on an attacked square. (The
        // landing square is checked again, with the rook moved, by the
        // legality filter: the rook may have been shielding it on the rank.)
        bool safe = true;
        for (Square s = std::min(king_from, king_to); s <= std::max(king_from, king_to) && safe; ++s)
            if (s != king_from && attacked(s)) safe = false;
        if (!safe) continue;

        const Square to = variant_ == Variant::Chess960 ? rook_from : king_to;
        out.push_back({king_from, to, PieceType::None, king_side ? MoveFlag::CastleKing : MoveFlag::CastleQueen});
    }
    // STUB (void)king_from; (void)out; (void)them;
    // END SOLUTION
}

void Position::generate_drops(MoveList& out) const {
    // BEGIN SOLUTION(track13): Crazyhouse drops: every piece type in our pocket onto every empty square; no pawns on the first or last rank.
    const Color us = side_;
    for (const PieceType t : {PieceType::Pawn, PieceType::Knight, PieceType::Bishop, PieceType::Rook, PieceType::Queen}) {
        if (pocket(us, t) == 0) continue;
        for (Square s = 0; s < 64; ++s) {
            if (!at(s).empty()) continue;
            if (t == PieceType::Pawn && (rank_of(s) == 0 || rank_of(s) == 7)) continue;
            out.push_back(Move::drop(t, s));
        }
    }
    // STUB (void)out;
    // END SOLUTION
}

template <GenType T>
void Position::generate_variant(MoveList& out) const {
    if (variant_end() != VariantEnd::None) return;  // the game is over: no moves
    const std::size_t first = out.size();
    generate_pseudo_legal<T>(out);  // castling: generate_castling_variant
    if constexpr (T != GenType::Captures)
        if (variant_ == Variant::Crazyhouse) generate_drops(out);

    Position scratch = *this;
    const Color us = side_;
    const Square king = king_square(us);
    const bool check = in_check();
    const bool atomic = variant_ == Variant::Atomic;
    std::size_t kept = first;
    for (std::size_t i = first; i < out.size(); ++i) {
        const Move m = out[i];
        if (atomic) {
            if (at(m.from).type == PieceType::King && is_capture(m)) continue;  // a king can't capture: it would explode
        } else if (!check && (m.is_drop() || (m.from != king && m.flag != MoveFlag::EnPassant && !aligned(m.from, king)))) {
            out[kept++] = m;  // the same shortcut as standard chess (a drop can't uncover a check)
            continue;
        }
        const UndoInfo undo = scratch.do_move(m);
        if (scratch.legal_after_variant_move(us)) out[kept++] = m;
        scratch.undo_move(m, undo);
    }
    out.resize_down(kept);
}

template void Position::generate_variant<GenType::All>(MoveList&) const;
template void Position::generate_variant<GenType::Captures>(MoveList&) const;
template void Position::generate_variant<GenType::Quiets>(MoveList&) const;
template void Position::generate_castling_variant<GenType::All>(Square, MoveList&) const;
template void Position::generate_castling_variant<GenType::Quiets>(Square, MoveList&) const;

// ---------------------------------------------------------------------------
// Making and unmaking moves
// ---------------------------------------------------------------------------

UndoInfo Position::do_move_variant(const Move& m) {
    UndoInfo undo{.captured = NoPiece, .castling = castling_, .en_passant = en_passant_,
                  .halfmove_clock = halfmove_clock_, .key = key_};
    const Color us = side_, them = ~side_;
    const int rank = rank_of(m.from);
    if (variant_ == Variant::ThreeCheck) undo.variant_info = static_cast<std::uint8_t>(checks_[0] | (checks_[1] << 2));
    key_ ^= zobrist::castling(castling_) ^ zobrist::en_passant(en_passant_);
    en_passant_ = NoSquare;

    if (m.flag == MoveFlag::Drop) {
        // BEGIN SOLUTION(track13): Crazyhouse drop: the piece leaves our pocket and appears on the square.
        put(m.to, Piece{m.dropped(), us});
        pocket_add(us, m.dropped(), -1);
        // STUB (void)us;
        // END SOLUTION
        halfmove_clock_ = m.dropped() == PieceType::Pawn ? 0 : halfmove_clock_ + 1;
    } else if (m.flag == MoveFlag::CastleKing || m.flag == MoveFlag::CastleQueen) {
        const bool king_side = m.flag == MoveFlag::CastleKing;
        const Square rook_from = variant_ == Variant::Chess960 ? m.to : castle_rook_[right_index(us, king_side)];
        const Square king_to = make_square(king_side ? 6 : 2, rank);
        const Square rook_to = make_square(king_side ? 5 : 3, rank);
        // Lift both pieces first: in Chess960 a destination may be the other piece's start.
        const Piece king = remove(m.from);
        const Piece rook = remove(rook_from);
        put(king_to, king);
        put(rook_to, rook);
        kings_[idx(us)] = king_to;
        castling_ &= static_cast<std::uint8_t>(~color_rights(us));
        halfmove_clock_ = halfmove_clock_ + 1;
    } else {
        const Piece moving = at(m.from);
        const bool en_passant = m.flag == MoveFlag::EnPassant;
        const Square captured_on = en_passant ? make_square(file_of(m.to), rank) : m.to;
        const bool capture = en_passant || !at(m.to).empty();
        if (capture) {
            if (variant_ == Variant::Crazyhouse) {
                // BEGIN SOLUTION(track13): Crazyhouse capture: the captured piece joins our pocket (a promoted one as a pawn).
                const bool was_promoted = is_promoted(captured_on);
                undo.variant_info = was_promoted ? 1 : 0;
                promoted_ &= ~(std::uint64_t{1} << captured_on);
                pocket_add(us, was_promoted ? PieceType::Pawn : at(captured_on).type, +1);
                // STUB (void)captured_on;
                // END SOLUTION
            }
            const Piece captured = remove(captured_on);
            if (!en_passant) undo.captured = captured;
            if (captured.type == PieceType::King) kings_[idx(them)] = NoSquare;  // atomic: kings can be taken
            lose_castling_on(captured_on);
        }
        halfmove_clock_ = (moving.type == PieceType::Pawn || capture) ? 0 : halfmove_clock_ + 1;

        remove(m.from);
        const Piece placed = m.flag == MoveFlag::Promotion ? Piece{m.promotion, us} : moving;
        put(m.to, placed);
        if (variant_ == Variant::Crazyhouse) {
            if (m.flag == MoveFlag::Promotion || is_promoted(m.from)) promoted_ |= std::uint64_t{1} << m.to;
            promoted_ &= ~(std::uint64_t{1} << m.from);
        }
        if (moving.type == PieceType::King) {
            kings_[idx(us)] = m.to;
            castling_ &= static_cast<std::uint8_t>(~color_rights(us));
        }
        lose_castling_on(m.from);

        if (capture && variant_ == Variant::Atomic) {
            // BEGIN SOLUTION(track13): Atomic explosion: the capturer and every non-pawn piece next to the capture square disappear (record them in undo for undo_move); exploded kings and castling rooks take their rights with them.
            undo.variant_info = static_cast<std::uint8_t>(std::to_underlying(moving.type));  // nonzero: a capture
            remove(m.to);  // the capturer
            for (std::size_t k = 0; k < KingSteps.size(); ++k) {
                const int f = file_of(m.to) + KingSteps[k].df, r = rank_of(m.to) + KingSteps[k].dr;
                if (!on_board(f, r)) continue;
                const Square s = make_square(f, r);
                const Piece p = at(s);
                if (p.empty() || p.type == PieceType::Pawn) continue;
                undo.exploded |= nibble(p) << (4 * k);
                remove(s);
                lose_castling_on(s);
                if (p.type == PieceType::King) {
                    kings_[idx(p.color)] = NoSquare;
                    castling_ &= static_cast<std::uint8_t>(~color_rights(p.color));
                }
            }
            // STUB (void)moving;
            // END SOLUTION
        } else if (m.flag == MoveFlag::DoublePush) {
            for (const int df : {-1, 1}) {
                const int nf = file_of(m.to) + df;
                if (on_board(nf, rank_of(m.to)) && at(make_square(nf, rank_of(m.to))) == Piece{PieceType::Pawn, them})
                    en_passant_ = make_square(file_of(m.to), (rank_of(m.from) + rank_of(m.to)) / 2);
            }
        }
    }

    key_ ^= zobrist::castling(castling_) ^ zobrist::en_passant(en_passant_) ^ zobrist::keys.black_to_move;
    if (side_ == Color::Black) ++fullmove_number_;
    side_ = them;

    // BEGIN SOLUTION(track13): Three-check: if the move gave check, count it (and keep the hash in step). undo_move restores the counters from undo.variant_info.
    if (variant_ == Variant::ThreeCheck && in_check()) {
        auto& n = checks_[idx(us)];
        key_ ^= checks_key(us, n);
        n = static_cast<std::uint8_t>(std::min(n + 1, 3));
        key_ ^= checks_key(us, n);
    }
    // END SOLUTION
    return undo;
}

void Position::undo_move_variant(const Move& m, const UndoInfo& undo) {
    side_ = ~side_;
    if (side_ == Color::Black) --fullmove_number_;
    const Color us = side_, them = ~us;
    const int rank = rank_of(m.from);

    if (m.flag == MoveFlag::Drop) {
        square(m.to) = NoPiece;
        ++pocket_[idx(us)][tidx(m.dropped())];
    } else if (m.flag == MoveFlag::CastleKing || m.flag == MoveFlag::CastleQueen) {
        const bool king_side = m.flag == MoveFlag::CastleKing;
        const Square rook_from = variant_ == Variant::Chess960 ? m.to : castle_rook_[right_index(us, king_side)];
        square(make_square(king_side ? 6 : 2, rank)) = NoPiece;
        square(make_square(king_side ? 5 : 3, rank)) = NoPiece;
        square(m.from) = Piece{PieceType::King, us};
        square(rook_from) = Piece{PieceType::Rook, us};
        kings_[idx(us)] = m.from;
    } else if (variant_ == Variant::Atomic && undo.variant_info != 0) {
        // An explosion: put back the neighbours, the capturer and the captured piece.
        for (std::size_t k = 0; k < KingSteps.size(); ++k) {
            const std::uint32_t n = (undo.exploded >> (4 * k)) & 15;
            if (n == 0) continue;
            const Square s = make_square(file_of(m.to) + KingSteps[k].df, rank_of(m.to) + KingSteps[k].dr);
            square(s) = from_nibble(n);
            if (square(s).type == PieceType::King) kings_[idx(square(s).color)] = s;
        }
        square(m.from) = Piece{static_cast<PieceType>(undo.variant_info), us};
        if (m.flag == MoveFlag::EnPassant) {
            square(make_square(file_of(m.to), rank)) = Piece{PieceType::Pawn, them};
        } else {
            square(m.to) = undo.captured;
            if (undo.captured.type == PieceType::King) kings_[idx(them)] = m.to;
        }
    } else {
        const Piece moved = m.flag == MoveFlag::Promotion ? Piece{PieceType::Pawn, us} : at(m.to);
        square(m.from) = moved;
        square(m.to) = undo.captured;
        if (moved.type == PieceType::King) kings_[idx(us)] = m.from;
        if (undo.captured.type == PieceType::King) kings_[idx(them)] = m.to;
        if (m.flag == MoveFlag::EnPassant) square(make_square(file_of(m.to), rank)) = Piece{PieceType::Pawn, them};
        if (variant_ == Variant::Crazyhouse) {
            const auto to_bit = std::uint64_t{1} << m.to;
            if ((promoted_ & to_bit) && m.flag != MoveFlag::Promotion) promoted_ |= std::uint64_t{1} << m.from;
            promoted_ &= ~to_bit;
            if (undo.variant_info & 1) promoted_ |= to_bit;  // the captured piece was a promoted one
            const bool capture = m.flag == MoveFlag::EnPassant || !undo.captured.empty();
            if (capture) {
                const PieceType gained = (undo.variant_info & 1) || m.flag == MoveFlag::EnPassant ? PieceType::Pawn
                                                                                                  : undo.captured.type;
                --pocket_[idx(us)][tidx(gained)];
            }
        }
    }
    if (variant_ == Variant::ThreeCheck)
        checks_ = {static_cast<std::uint8_t>(undo.variant_info & 3), static_cast<std::uint8_t>((undo.variant_info >> 2) & 3)};
    castling_ = undo.castling;
    en_passant_ = undo.en_passant;
    halfmove_clock_ = undo.halfmove_clock;
    key_ = undo.key;
}

}  // namespace chess
