#pragma once
// Bitboards: a set of squares packed into one 64-bit word (bit i = square i),
// and attack tables that the *compiler* builds (track 1: constexpr; track 2:
// <bit> operations).
//
// Bitboard is a strong type: it wraps std::uint64_t so that a set of squares
// can't be mixed up with a hash key, a node count or a square index by
// accident. It is also a range: `for (Square s : bb)` visits each square.

#include <array>
#include <bit>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <iterator>

#include "core/types.hpp"

namespace chess {

class Bitboard {
public:
    constexpr Bitboard() = default;
    constexpr explicit Bitboard(std::uint64_t bits) : bits_(bits) {}
    static constexpr Bitboard of(Square s) { return Bitboard{std::uint64_t{1} << s}; }

    [[nodiscard]] constexpr std::uint64_t bits() const { return bits_; }
    [[nodiscard]] constexpr bool empty() const { return bits_ == 0; }
    [[nodiscard]] constexpr bool contains(Square s) const { return ((bits_ >> s) & 1) != 0; }

    // BEGIN SOLUTION(track2): popcount / lowest set bit / pop the lowest set bit with <bit>.
    [[nodiscard]] constexpr int count() const { return std::popcount(bits_); }
    [[nodiscard]] constexpr Square lsb() const { return std::countr_zero(bits_); }  // 64 if empty
    constexpr Square pop_lsb() {
        const Square s = lsb();
        bits_ &= bits_ - 1;  // clears the lowest set bit
        return s;
    }
    // STUB [[nodiscard]] constexpr int count() const { return 0; }
    // STUB [[nodiscard]] constexpr Square lsb() const { return 64; }
    // STUB constexpr Square pop_lsb() { bits_ = 0; return 64; }
    // END SOLUTION

    constexpr Bitboard& set(Square s) {
        bits_ |= std::uint64_t{1} << s;
        return *this;
    }

    friend constexpr Bitboard operator|(Bitboard a, Bitboard b) { return Bitboard{a.bits_ | b.bits_}; }
    friend constexpr Bitboard operator&(Bitboard a, Bitboard b) { return Bitboard{a.bits_ & b.bits_}; }
    friend constexpr Bitboard operator^(Bitboard a, Bitboard b) { return Bitboard{a.bits_ ^ b.bits_}; }
    constexpr Bitboard operator~() const { return Bitboard{~bits_}; }
    constexpr Bitboard& operator|=(Bitboard o) { return *this = *this | o; }
    constexpr Bitboard& operator&=(Bitboard o) { return *this = *this & o; }
    constexpr auto operator<=>(const Bitboard&) const = default;

    // Iterating a bitboard yields its squares in increasing order. The
    // iterator is just a copy of the remaining bits; end is a sentinel.
    class iterator {
    public:
        using value_type = Square;
        using difference_type = std::ptrdiff_t;
        constexpr iterator() = default;
        constexpr explicit iterator(std::uint64_t bits) : bits_(bits) {}
        constexpr Square operator*() const { return std::countr_zero(bits_); }
        constexpr iterator& operator++() {
            bits_ &= bits_ - 1;
            return *this;
        }
        constexpr iterator operator++(int) {
            iterator old = *this;
            ++*this;
            return old;
        }
        constexpr bool operator==(std::default_sentinel_t) const { return bits_ == 0; }

    private:
        std::uint64_t bits_ = 0;
    };
    constexpr iterator begin() const { return iterator{bits_}; }
    constexpr std::default_sentinel_t end() const { return {}; }

private:
    std::uint64_t bits_ = 0;
};
static_assert(sizeof(Bitboard) == sizeof(std::uint64_t), "a strong type costs nothing");
static_assert(std::input_iterator<Bitboard::iterator>);

// ---------------------------------------------------------------------------
// Steps, shared by the attack tables and the move generator.
// ---------------------------------------------------------------------------
struct Step {
    int df;  // file delta
    int dr;  // rank delta
};
inline constexpr std::array<Step, 8> KnightSteps{{{1, 2}, {2, 1}, {2, -1}, {1, -2}, {-1, -2}, {-2, -1}, {-2, 1}, {-1, 2}}};
inline constexpr std::array<Step, 8> KingSteps{{{1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}, {1, -1}}};
inline constexpr std::array<Step, 4> RookDirections{{{1, 0}, {-1, 0}, {0, 1}, {0, -1}}};
inline constexpr std::array<Step, 4> BishopDirections{{{1, 1}, {1, -1}, {-1, 1}, {-1, -1}}};

// ---------------------------------------------------------------------------
// Attack tables for "leapers" (pieces whose attacks don't depend on blockers),
// computed at compile time. `consteval` means: this function can *only* run in
// the compiler, so the tables cost nothing at startup.
// ---------------------------------------------------------------------------
using AttackTable = std::array<Bitboard, 64>;

template <std::size_t N>
consteval AttackTable leaper_attacks(const std::array<Step, N>& steps) {
    AttackTable table{};
    // BEGIN SOLUTION(track1): For every square, set the bit of each on-board target of `steps`.
    for (Square s = 0; s < 64; ++s) {
        for (const auto [df, dr] : steps) {
            const int f = file_of(s) + df, r = rank_of(s) + dr;
            if (on_board(f, r)) table[static_cast<std::size_t>(s)].set(make_square(f, r));
        }
    }
    // STUB (void)steps;
    // END SOLUTION
    return table;
}

// Pawn captures go diagonally *forward*, so they depend on the color.
consteval AttackTable pawn_attacks(Color c) {
    const int dr = c == Color::White ? 1 : -1;
    return leaper_attacks(std::array<Step, 2>{{{-1, dr}, {1, dr}}});
}

inline constexpr AttackTable KnightAttacks = leaper_attacks(KnightSteps);
inline constexpr AttackTable KingAttacks = leaper_attacks(KingSteps);
inline constexpr std::array<AttackTable, 2> PawnAttacks{pawn_attacks(Color::White), pawn_attacks(Color::Black)};

// BEGIN SOLUTION(track1): Prove the tables right at compile time with static_assert.
static_assert(KnightAttacks[0] == (Bitboard::of(10) | Bitboard::of(17)), "knight on a1 attacks c2 and b3");
static_assert(KnightAttacks[28].bits() == 0x0000'2844'0044'2800, "knight on e4: d2 f2 c3 g3 c5 g5 d6 f6");
static_assert(KingAttacks[0] == (Bitboard::of(1) | Bitboard::of(8) | Bitboard::of(9)), "king on a1: b1 a2 b2");
static_assert(PawnAttacks[0][12] == (Bitboard::of(19) | Bitboard::of(21)), "white pawn e2 attacks d3, f3");
static_assert(PawnAttacks[1][8] == Bitboard::of(1), "black pawn a2 attacks b1 only");
// END SOLUTION

constexpr const AttackTable& pawn_attacks_of(Color c) { return PawnAttacks[static_cast<std::size_t>(c)]; }

}  // namespace chess
