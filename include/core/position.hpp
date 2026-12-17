/**
 * @file position.hpp
 * @brief A chess position and the rules: legal move generation, making and
 *        unmaking moves, hashing and draw helpers.
 *
 * A position holds where the pieces are, whose move it is, castling rights,
 * the en passant square and the move counters.
 *
 * Position is a value type (rule of zero): it owns no resources, copies are
 * independent and cheap (a few hundred bytes, no heap), and two positions are
 * equal when all their fields are equal.
 */
#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "core/movelist.hpp"
#include "core/types.hpp"

namespace chess {

/** @brief FEN of the standard initial position. */
inline constexpr std::string_view StartFen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

/**
 * @brief The first FEN field: the pieces, rank 8 first, a digit for each run of empty squares.
 * @param board The pieces by square (a1 = 0).
 * @return E.g. "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR".
 */
std::string board_fen(const std::array<Piece, 64>& board);

/** @brief Which moves Position::generate produces; chosen at compile time. */
enum class GenType { All, Captures };

/**
 * @brief What Position::undo_move needs to restore that the move itself
 *        doesn't record.
 */
struct UndoInfo {
    Piece captured{};  // NoPiece for quiet moves and en passant
    std::uint8_t castling = NoCastling;
    Square en_passant = NoSquare;
    int halfmove_clock = 0;
    std::uint64_t key = 0;  // the Zobrist hash before the move
};

/**
 * @brief A chess position that knows the rules.
 *
 * Every Position built by from_fen() or start() is playable: one king per
 * side, the side not to move not in check, and castling rights and en
 * passant square consistent with the board. Not thread-safe for writes;
 * concurrent const use is fine.
 */
class Position {
public:
    /** @brief An empty board with White to move; not playable until pieces are added. */
    Position() = default;

    /** @brief The standard initial position. */
    static Position start();
    /**
     * @brief Parses a FEN string.
     *
     * The castling, en passant and move-counter fields are optional and
     * default to "- - 0 1".
     *
     * @param fen The FEN text.
     * @return The position, or a message saying why the text is malformed or
     *         describes an impossible position.
     */
    static std::expected<Position, std::string> from_fen(std::string_view fen);
    /**
     * @brief Writes the position as FEN.
     * @return The six-field FEN string.
     */
    std::string fen() const;

    /**
     * @brief The piece on a square.
     * @param s A square in 0..63.
     * @return The piece, or NoPiece if the square is empty.
     */
    Piece at(Square s) const { return board_[static_cast<std::size_t>(s)]; }
    /** @brief The side to move. */
    Color side_to_move() const { return side_; }
    /** @brief The castling rights, as a set of CastlingRights flags. */
    std::uint8_t castling_rights() const { return castling_; }
    /**
     * @brief The en passant target square.
     * @return The square a pawn just skipped, or NoSquare. It is set only when
     *         an enemy pawn stands next to the pushed pawn (or when FEN says so).
     */
    Square en_passant_square() const { return en_passant_; }
    /** @brief Half-moves since the last capture or pawn move (for the 50-move rule). */
    int halfmove_clock() const { return halfmove_clock_; }
    /** @brief The move number; starts at 1 and increases after each Black move. */
    int fullmove_number() const { return fullmove_number_; }

    /**
     * @brief Where a king stands.
     * @param c The king's color.
     * @return Its square, or NoSquare on a board without that king.
     */
    Square king_square(Color c) const { return kings_[static_cast<std::size_t>(c)]; }
    /**
     * @brief Tests whether a square is attacked.
     * @param s The square; NoSquare is never attacked.
     * @param by The attacking side.
     * @return True if any piece of color `by` attacks `s`, whatever stands on `s`.
     */
    bool is_attacked(Square s, Color by) const;
    /** @brief True if the side to move is in check. */
    bool in_check() const { return is_attacked(king_square(side_), ~side_); }
    /**
     * @brief Tests whether a move captures something.
     * @param m A move of the side to move.
     * @return True if `m` lands on an occupied square or is en passant.
     */
    bool is_capture(const Move& m) const { return m.flag == MoveFlag::EnPassant || !at(m.to).empty(); }

    /**
     * @brief Lists the legal moves of the side to move.
     * @return The moves, in a heap-allocated vector; prefer generate() in hot code.
     */
    std::vector<Move> legal_moves() const;
    /**
     * @brief Appends the legal moves of kind `T` to a list. Never allocates.
     * @param out The list to append to; moves already in it are kept.
     */
    template <GenType T = GenType::All>
    void generate(MoveList& out) const;

    /**
     * @brief Plays a move in place.
     * @param m A move from generate() or legal_moves() for this position; not
     *        checked, so anything else corrupts the position.
     */
    void make_move(const Move& m);
    /**
     * @brief Plays a move in place and returns what undo_move() needs to take it back.
     * @param m A legal move for this position; not checked.
     * @return The state to pass to undo_move().
     */
    [[nodiscard]] UndoInfo do_move(const Move& m);
    /**
     * @brief Takes back the move do_move() just played.
     * @param m The same move that was passed to do_move().
     * @param undo What that do_move() call returned.
     */
    void undo_move(const Move& m, const UndoInfo& undo);
    /**
     * @brief Passes: the other side moves next and the board is unchanged.
     *
     * Used for null-move pruning in a search. Clears the en passant square
     * and does not advance the full-move number.
     *
     * @return The state to pass to undo_null_move().
     * @note Never call it while in check: the result would let a king be captured.
     */
    [[nodiscard]] UndoInfo do_null_move();
    /**
     * @brief Takes back do_null_move().
     * @param undo What that do_null_move() call returned.
     */
    void undo_null_move(const UndoInfo& undo);
    /**
     * @brief Plays a move on a copy (copy/make).
     * @param m A legal move for this position; not checked.
     * @return The position after `m`; this one is unchanged.
     */
    Position after(const Move& m) const;

    /**
     * @brief The Zobrist hash, kept up to date incrementally by the move functions.
     * @return The same value compute_hash() would return.
     */
    std::uint64_t hash() const { return key_; }
    /**
     * @brief Computes the Zobrist hash from scratch.
     * @return The hash; slow, used to check the incremental one.
     */
    std::uint64_t compute_hash() const;

    /**
     * @brief Tests for a dead draw by material.
     * @return True if neither side could ever checkmate: bare kings, a single
     *         minor piece, or only bishops all on squares of one color.
     */
    bool insufficient_material() const;
    /**
     * @brief Compares positions for the threefold repetition rule.
     * @param other The position to compare with.
     * @return True if placement, side to move, castling rights and en passant
     *         square match; the move counters are ignored.
     */
    bool same_position(const Position& other) const;

    /** @brief Equal when every field matches, move counters included. */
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
    int halfmove_clock_ = 0;   // half-moves since the last capture or pawn move (50-move rule)
    int fullmove_number_ = 1;  // starts at 1, increases after Black moves
};

extern template void Position::generate<GenType::All>(MoveList&) const;
extern template void Position::generate<GenType::Captures>(MoveList&) const;

}  // namespace chess
