/**
 * @file bitboard.hpp
 * @brief Bitboards (a set of squares packed into one 64-bit word, bit i =
 *        square i) and the leaper attack tables, built at compile time.
 *
 * Bitboard is a strong type: it wraps std::uint64_t so that a set of squares
 * can't be mixed up with a hash key, a node count or a square index by
 * accident. It is also a range: `for (Square s : bb)` visits each square.
 */
#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <iterator>

#include "core/types.hpp"

namespace chess {

/** @brief A set of squares, one bit per square (bit i = square i). */
class Bitboard {
public:
    /** @brief The empty set. */
    constexpr Bitboard() = default;
    /**
     * @brief Wraps raw bits.
     * @param bits Bit i set means square i is in the set.
     */
    constexpr explicit Bitboard(std::uint64_t bits) : bits_(bits) {}
    /**
     * @brief The set holding one square.
     * @param s A square in 0..63.
     * @return A bitboard with only bit `s` set.
     */
    static constexpr Bitboard of(Square s) { return Bitboard{std::uint64_t{1} << s}; }

    /** @brief The raw 64-bit word. */
    [[nodiscard]] constexpr std::uint64_t bits() const { return bits_; }
    /**
     * @brief Tests membership.
     * @param s A square in 0..63.
     * @return True if `s` is in the set.
     */
    [[nodiscard]] constexpr bool contains(Square s) const { return ((bits_ >> s) & 1) != 0; }

    /**
     * @brief Adds a square to the set.
     * @param s A square in 0..63.
     * @return This bitboard, for chaining.
     */
    constexpr Bitboard& set(Square s) {
        bits_ |= std::uint64_t{1} << s;
        return *this;
    }

    /**
     * @brief Set union.
     * @param a One set.
     * @param b The other set.
     * @return The squares in `a`, `b` or both.
     */
    friend constexpr Bitboard operator|(Bitboard a, Bitboard b) { return Bitboard{a.bits_ | b.bits_}; }
    /** @brief Two bitboards are equal when they hold the same squares. */
    constexpr bool operator==(const Bitboard&) const = default;

    /**
     * @brief Input iterator over the squares of a bitboard, in increasing order.
     *
     * The iterator is just a copy of the bits not yet visited; end() is a
     * sentinel that compares equal once none are left.
     */
    class iterator {
    public:
        using value_type = Square;
        using difference_type = std::ptrdiff_t;
        /** @brief An exhausted iterator. */
        constexpr iterator() = default;
        /**
         * @brief Starts iterating over a set of squares.
         * @param bits The squares still to visit.
         */
        constexpr explicit iterator(std::uint64_t bits) : bits_(bits) {}
        /** @brief The lowest square not yet visited. */
        constexpr Square operator*() const { return std::countr_zero(bits_); }
        /** @brief Moves to the next square (clears the lowest set bit). */
        constexpr iterator& operator++() {
            bits_ &= bits_ - 1;
            return *this;
        }
        /** @brief Post-increment; returns the iterator as it was before. */
        constexpr iterator operator++(int) {
            iterator old = *this;
            ++*this;
            return old;
        }
        /** @brief True once every square has been visited. */
        constexpr bool operator==(std::default_sentinel_t) const { return bits_ == 0; }

    private:
        std::uint64_t bits_ = 0;
    };
    /** @brief An iterator at the lowest square of the set. */
    constexpr iterator begin() const { return iterator{bits_}; }
    /** @brief The end sentinel. */
    constexpr std::default_sentinel_t end() const { return {}; }

private:
    std::uint64_t bits_ = 0;
};
static_assert(sizeof(Bitboard) == sizeof(std::uint64_t), "a strong type costs nothing");
static_assert(std::input_iterator<Bitboard::iterator>);

// ---------------------------------------------------------------------------
// Steps, shared by the attack tables and the move generator.
// ---------------------------------------------------------------------------

/** @brief A displacement on the board, in files and ranks. */
struct Step {
    int df;  // file delta
    int dr;  // rank delta
};
/** @brief The eight knight jumps. */
inline constexpr std::array<Step, 8> KnightSteps{{{1, 2}, {2, 1}, {2, -1}, {1, -2}, {-1, -2}, {-2, -1}, {-2, 1}, {-1, 2}}};
/** @brief The eight king steps. */
inline constexpr std::array<Step, 8> KingSteps{{{1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}, {1, -1}}};
/** @brief The four orthogonal directions a rook (or queen) slides in. */
inline constexpr std::array<Step, 4> RookDirections{{{1, 0}, {-1, 0}, {0, 1}, {0, -1}}};
/** @brief The four diagonal directions a bishop (or queen) slides in. */
inline constexpr std::array<Step, 4> BishopDirections{{{1, 1}, {1, -1}, {-1, 1}, {-1, -1}}};

// ---------------------------------------------------------------------------
// Attack tables for "leapers" (pieces whose attacks don't depend on blockers).
// The builders are consteval, so they can only run in the compiler and the
// tables cost nothing at startup.
// ---------------------------------------------------------------------------

/** @brief For each square 0..63, the set of squares a piece there attacks. */
using AttackTable = std::array<Bitboard, 64>;

/**
 * @brief Builds the attack table of a piece that jumps by fixed steps.
 * @param steps The displacements the piece can make; ones that leave the board are dropped.
 * @return For each square, the on-board squares one step away.
 */
template <std::size_t N>
consteval AttackTable leaper_attacks(const std::array<Step, N>& steps) {
    AttackTable table{};
    for (Square s = 0; s < 64; ++s) {
        for (const auto [df, dr] : steps) {
            const int f = file_of(s) + df, r = rank_of(s) + dr;
            if (on_board(f, r)) table[static_cast<std::size_t>(s)].set(make_square(f, r));
        }
    }
    return table;
}

/**
 * @brief Builds the pawn capture table for one color.
 * @param c The pawn's color; captures go diagonally forward, so they depend on it.
 * @return For each square, the squares a pawn of color `c` there attacks.
 */
consteval AttackTable pawn_attacks(Color c) {
    const int dr = c == Color::White ? 1 : -1;
    return leaper_attacks(std::array<Step, 2>{{{-1, dr}, {1, dr}}});
}

/** @brief Squares a knight attacks, by square. */
inline constexpr AttackTable KnightAttacks = leaper_attacks(KnightSteps);
/** @brief Squares a king attacks, by square. */
inline constexpr AttackTable KingAttacks = leaper_attacks(KingSteps);
/** @brief Squares a pawn attacks, indexed by Color then square. */
inline constexpr std::array<AttackTable, 2> PawnAttacks{pawn_attacks(Color::White), pawn_attacks(Color::Black)};

static_assert(KnightAttacks[0] == (Bitboard::of(10) | Bitboard::of(17)), "knight on a1 attacks c2 and b3");
static_assert(KnightAttacks[28].bits() == 0x0000'2844'0044'2800, "knight on e4: d2 f2 c3 g3 c5 g5 d6 f6");
static_assert(KingAttacks[0] == (Bitboard::of(1) | Bitboard::of(8) | Bitboard::of(9)), "king on a1: b1 a2 b2");
static_assert(PawnAttacks[0][12] == (Bitboard::of(19) | Bitboard::of(21)), "white pawn e2 attacks d3, f3");
static_assert(PawnAttacks[1][8] == Bitboard::of(1), "black pawn a2 attacks b1 only");

/**
 * @brief The pawn attack table of one color.
 * @param c The pawns' color.
 * @return PawnAttacks for `c`.
 */
constexpr const AttackTable& pawn_attacks_of(Color c) { return PawnAttacks[static_cast<std::size_t>(c)]; }

}  // namespace chess
