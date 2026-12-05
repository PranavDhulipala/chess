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

namespace chess {

inline constexpr std::string_view StartFen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

// Which moves to generate (track 1: a compile-time choice, see Position::generate).
enum class GenType { All, Captures, Quiets };

// Everything make/unmake needs to restore that can't be recomputed from the move.
struct UndoInfo {
    Piece captured{};
    std::uint8_t castling = NoCastling;
    Square en_passant = NoSquare;
    int halfmove_clock = 0;
    std::uint64_t key = 0;
};

class CHESS_CORE_API Position {
public:
    Position() = default;  // empty board, White to move

    static Position start();
    // Parses a FEN string. Returns an error message for malformed or impossible positions.
    static std::expected<Position, std::string> from_fen(std::string_view fen);
    std::string fen() const;

    Piece at(Square s) const { return board_[static_cast<std::size_t>(s)]; }
    Color side_to_move() const { return side_; }
    std::uint8_t castling_rights() const { return castling_; }
    Square en_passant_square() const { return en_passant_; }
    int halfmove_clock() const { return halfmove_clock_; }
    int fullmove_number() const { return fullmove_number_; }

    Square king_square(Color c) const { return kings_[static_cast<std::size_t>(c)]; }
    // Is square `s` attacked by any piece of color `by`?
    bool is_attacked(Square s, Color by) const;
    bool in_check() const { return is_attacked(king_square(side_), ~side_); }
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
    bool insufficient_material() const;
    // Same placement, side to move, castling rights and en passant square
    // (used for the threefold repetition rule; ignores move counters).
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

    std::array<Piece, 64> board_{};
    std::array<Square, 2> kings_{NoSquare, NoSquare};  // cached king squares, by Color
    std::uint64_t key_ = 0;                            // Zobrist hash
    Color side_ = Color::White;
    std::uint8_t castling_ = NoCastling;
    Square en_passant_ = NoSquare;
    int halfmove_clock_ = 0;   // moves since the last capture or pawn move (50-move rule)
    int fullmove_number_ = 1;  // starts at 1, increases after Black moves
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
