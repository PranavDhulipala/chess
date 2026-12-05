#pragma once
// A chess position: where the pieces are, whose move it is, castling rights,
// the en passant square and the move counters. Knows the rules: which moves
// are legal and how to play them.
//
// Position is a *value type* (rule of zero): it owns no resources, copies are
// independent and cheap (a few hundred bytes, no heap), and two positions are
// equal when all their fields are equal.

#include <array>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory_resource>
#include <string>
#include <string_view>
#include <vector>

#include "core/export.hpp"
#include "core/movelist.hpp"
#include "core/types.hpp"
#include "core/variant.hpp"

namespace chess {

inline constexpr std::string_view StartFen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

// Which moves to generate (track 1: a compile-time choice, see Position::generate).
enum class GenType { All, Captures, Quiets };

// Everything make/unmake needs to restore that can't be recomputed from the move.
// The two variant fields (track 13) live in what used to be padding, so the
// struct is still 24 bytes and standard chess copies no more than before.
struct UndoInfo {
    Piece captured{};
    std::uint8_t castling = NoCastling;
    std::uint8_t variant_info = 0;  // three-check: old check counters; atomic: the capturer; crazyhouse: promoted flag
    Square en_passant = NoSquare;
    int halfmove_clock = 0;
    std::uint32_t exploded = 0;     // atomic: what each of the 8 neighbours of the capture square held (4 bits each)
    std::uint64_t key = 0;
};
static_assert(sizeof(UndoInfo) == 24, "the variant fields must fit in the old padding");

// How a Chess960 position writes its castling rights in FEN.
//   XFen      "KQkq" when the outermost rook castles, a file letter otherwise
//             (what most programs write; the standard start reads "KQkq")
//   Shredder  always the rook files: "HAha"
enum class CastlingNotation { XFen, Shredder };

class CHESS_CORE_API Position {
public:
    Position() = default;  // empty board, White to move

    static Position start();
    // Parses a FEN string. Returns an error message for malformed or impossible positions.
    static std::expected<Position, std::string> from_fen(std::string_view fen);
    std::string fen() const;

    // --- Variants (track 13). A Standard position never touches any of this.
    //
    // FEN extensions understood by from_fen(fen, variant):
    //   Chess960    castling as X-FEN ("KQkq", or the rook's file when it is not
    //               the outermost one) or Shredder-FEN ("HAha")
    //   ThreeCheck  checks given as a last field "+1+0" (White gave one), or
    //               checks remaining as "2+3" after the en passant field
    //   Crazyhouse  pockets after the placement, "[QNp]" or as a 9th rank
    //               "/QNp"; a promoted piece is marked with '~' ("Q~")
    // fen() writes them back: X-FEN, "+N+M" last, "[...]" with '~'.
    static std::expected<Position, std::string> from_fen(std::string_view fen, Variant variant);
    // The start position of a variant. Chess960: the standard arrangement
    // (number 518); use chess960_start for the others.
    static Position start(Variant variant);
    // Chess960 start position number `index` (0..959, Scharnagl numbering; 518 is the normal setup).
    static Position chess960_start(int index);
    std::string fen(CastlingNotation notation) const;

    Variant variant() const { return variant_; }
    // The square of the rook that castles for one right (WhiteKingSide, ...).
    // Standard: the corners. Chess960: wherever the FEN put it.
    Square castling_rook(CastlingRights right) const;
    // Three-check: how many checks `c` has given so far (0..3).
    int checks_given(Color c) const { return checks_[static_cast<std::size_t>(c)]; }
    // Crazyhouse: how many pieces of type t `c` holds in its pocket.
    int pocket(Color c, PieceType t) const {
        return pocket_[static_cast<std::size_t>(c)][static_cast<std::size_t>(t)];
    }
    // Crazyhouse: did the piece on `s` get there by promotion? (It goes back as a pawn when captured.)
    bool is_promoted(Square s) const { return ((promoted_ >> s) & 1) != 0; }
    // Has a variant rule ended the game (a king on the hill, a third check, a
    // king blown up)? Then there are no legal moves, and `*winner` is set.
    VariantEnd variant_end(Color* winner = nullptr) const;

    Piece at(Square s) const { return board_[static_cast<std::size_t>(s)]; }
    Color side_to_move() const { return side_; }
    std::uint8_t castling_rights() const { return castling_; }
    Square en_passant_square() const { return en_passant_; }
    int halfmove_clock() const { return halfmove_clock_; }
    int fullmove_number() const { return fullmove_number_; }

    Square king_square(Color c) const { return kings_[static_cast<std::size_t>(c)]; }
    // Is square `s` attacked by any piece of color `by`?
    bool is_attacked(Square s, Color by) const;
    bool in_check() const {
        // Atomic redefines check: kings that touch can't capture each other.
        if (variant_ == Variant::Atomic) [[unlikely]] return atomic_in_check();
        return is_attacked(king_square(side_), ~side_);
    }
    // Does `m` capture something (including en passant)?
    bool is_capture(const Move& m) const { return m.flag == MoveFlag::EnPassant || !at(m.to).empty(); }

    // All legal moves for the side to move.
    std::vector<Move> legal_moves() const;
    // Same, allocated from a memory resource (e.g. an arena) instead of the heap.
    std::pmr::vector<Move> legal_moves(std::pmr::memory_resource* resource) const;
    // Appends the legal moves of kind T to `out`. Never allocates.
    template <GenType T = GenType::All>
    void generate(MoveList& out) const;

    // Plays a move that came from legal_moves(). (No legality check: fast.)
    void make_move(const Move& m);
    // Same, and returns what undo_move needs to take it back (make/unmake).
    [[nodiscard]] UndoInfo do_move(const Move& m);
    void undo_move(const Move& m, const UndoInfo& undo);
    // "Passes": the other side moves next, nothing on the board changes (null-move
    // pruning in a search, track 9). Never call it while in check.
    [[nodiscard]] UndoInfo do_null_move();
    void undo_null_move(const UndoInfo& undo);
    // Returns a new position and leaves this one unchanged (copy/make).
    Position after(const Move& m) const;

    // Zobrist hash: kept up to date incrementally by make_move / do_move / undo_move.
    std::uint64_t hash() const { return key_; }
    // The same hash, computed from scratch (slow; used to check the incremental one).
    std::uint64_t compute_hash() const;

    // True if neither side can possibly checkmate (e.g. king vs king + knight).
    // Variants: neither side can possibly win by the variant's rules.
    bool insufficient_material() const;
    // Same placement, side to move, castling rights and en passant square
    // (used for the threefold repetition rule; ignores move counters).
    // Variants also compare check counters, pockets and promoted pieces.
    bool same_position(const Position& other) const;

    bool operator==(const Position&) const = default;

private:
    template <GenType T>
    void generate_pseudo_legal(MoveList& out) const;
    template <GenType T>
    void generate_castling(Square king_from, MoveList& out) const;
    Piece& square(Square s) { return board_[static_cast<std::size_t>(s)]; }
    void put(Square s, Piece p);     // place p on an empty square, updating the hash
    Piece remove(Square s);          // empty a square, updating the hash

    // The FEN parser. `variant` only relaxes the checks that differ in a
    // variant; the variant's own FEN fields are handled by from_fen(fen, variant).
    static std::expected<Position, std::string> parse_fen(std::string_view fen, Variant variant);

    // Track 13: the variant rules (position_variant.cpp), reached only when
    // variant_ != Variant::Standard.
    template <GenType T>
    void generate_variant(MoveList& out) const;
    template <GenType T>
    void generate_castling_variant(Square king_from, MoveList& out) const;
    void generate_drops(MoveList& out) const;
    [[nodiscard]] UndoInfo do_move_variant(const Move& m);
    void undo_move_variant(const Move& m, const UndoInfo& undo);
    bool atomic_in_check() const;
    bool kings_touch() const;
    bool legal_after_variant_move(Color us) const;
    std::uint64_t variant_hash() const;   // the keys of the variant state (checks, pockets, variant)
    void lose_castling_on(Square s);      // a castling rook (or a king) left, or exploded on, s
    void pocket_add(Color c, PieceType t, int delta);
    bool variant_insufficient_material() const;
    bool same_variant_state(const Position& other) const;
    std::string fen_variant(CastlingNotation notation) const;
    std::string base_fen(std::string_view placement_suffix, std::string_view castling) const;

    std::array<Piece, 64> board_{};
    std::array<Square, 2> kings_{NoSquare, NoSquare};  // cached king squares, by Color
    std::uint64_t key_ = 0;                            // Zobrist hash
    Color side_ = Color::White;
    std::uint8_t castling_ = NoCastling;
    Square en_passant_ = NoSquare;
    int halfmove_clock_ = 0;   // moves since the last capture or pawn move (50-move rule)
    int fullmove_number_ = 1;  // starts at 1, increases after Black moves

    // Track 13: variant state, about 32 bytes, constant in standard chess.
    Variant variant_ = Variant::Standard;
    std::array<std::int8_t, 4> castle_rook_{7, 0, 63, 56};  // by right WK, WQ, BK, BQ: h1 a1 h8 a8
    std::array<std::uint8_t, 2> checks_{};                  // three-check: checks given, by Color
    std::array<std::array<std::uint8_t, 6>, 2> pocket_{};   // crazyhouse: [Color][PieceType] (King unused)
    std::uint64_t promoted_ = 0;                            // crazyhouse: squares of promoted pieces
};

extern template CHESS_CORE_TEMPLATE_IMPORT void Position::generate<GenType::All>(MoveList&) const;
extern template CHESS_CORE_TEMPLATE_IMPORT void Position::generate<GenType::Captures>(MoveList&) const;
extern template CHESS_CORE_TEMPLATE_IMPORT void Position::generate<GenType::Quiets>(MoveList&) const;

// Hashing positions for unordered containers: the Zobrist key is already a
// good hash, so std::hash<Position> just returns it.
struct PositionHash {
    std::size_t operator()(const Position& p) const noexcept { return static_cast<std::size_t>(p.hash()); }
};

}  // namespace chess

template <>
struct std::hash<chess::Position> : chess::PositionHash {};
