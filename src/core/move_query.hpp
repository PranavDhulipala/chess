#pragma once
// Asking questions about lists of moves with ranges, concepts and algorithms
// (track 1).
//
// The functions take moves as std::span<const Move>: a non-owning view that
// accepts a std::vector, a MoveList or a C array without copying. Views are
// cheap, but they don't keep anything alive. The classic trap:
//
//     auto caps = captures(pos, pos.legal_moves());   // vector dies at the ';'
//     for (Move m : caps) ...                         // reads freed memory
//
// so the rvalue overloads are deleted: that line does not compile.

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <functional>
#include <iterator>
#include <numeric>
#include <ranges>
#include <span>
#include <string>
#include <vector>

#include "core/movelist.hpp"
#include "core/notation.hpp"
#include "core/position.hpp"

namespace chess {

// Anything moves can be appended to: std::vector<Move>, MoveList, std::pmr::vector<Move>, ...
template <class C>
concept MoveSink = requires(C& c, const Move& m) { c.push_back(m); };

// A range whose elements are Moves.
template <class R>
concept MoveRange = std::ranges::input_range<R> && std::same_as<std::ranges::range_value_t<R>, Move>;

// Appends the legal moves of kind T to any MoveSink.
template <GenType T = GenType::All, MoveSink Out>
void append_legal_moves(const Position& pos, Out& out) {
    MoveList list;
    pos.generate<T>(list);
    for (const Move& m : list) out.push_back(m);
}

// Standard piece values, indexed by PieceType (None, P, N, B, R, Q, K).
inline constexpr std::array<int, 7> PieceValue{0, 100, 320, 330, 500, 900, 0};
constexpr int value_of(PieceType t) { return PieceValue[static_cast<std::size_t>(t)]; }

// A lazy view of the moves in `moves` that capture something.
inline auto captures(const Position& pos, std::span<const Move> moves) {
    // BEGIN SOLUTION(track1): A lazy filter view over `moves` keeping captures (capture `pos` by reference).
    return moves | std::views::filter([&pos](const Move& m) { return pos.is_capture(m); });
    // STUB return moves | std::views::filter([&pos](const Move& m) { return (void)pos, (void)m, false; });
    // END SOLUTION
}
void captures(const Position&, std::vector<Move>&&) = delete;  // would dangle (see the top of this file)

// A lazy view of the moves made by pieces of type `t`.
inline auto moves_of(const Position& pos, std::span<const Move> moves, PieceType t) {
    return moves | std::views::filter([&pos, t](const Move& m) { return pos.at(m.from).type == t; });
}
void moves_of(const Position&, std::vector<Move>&&, PieceType) = delete;

// The UCI strings of any range of moves, e.g. {"e2e4", "g1f3"}.
template <MoveRange R>
std::vector<std::string> uci_strings(R&& moves) {
    // BEGIN SOLUTION(track1): A transform view to_uci, collected into a vector.
    std::vector<std::string> out;
    std::ranges::copy(moves | std::views::transform([](const Move& m) { return to_uci(m); }), std::back_inserter(out));
    return out;
    // STUB (void)moves; return {};
    // END SOLUTION
}

// The SAN of each move, sorted alphabetically (handy for stable test output).
inline std::vector<std::string> sorted_san(const Position& pos, std::span<const Move> moves) {
    auto san = moves | std::views::transform([&pos](const Move& m) { return to_san(pos, m); });
    std::vector<std::string> out(san.begin(), san.end());
    std::ranges::sort(out);
    return out;
}

// Move ordering for a search: captures first, most valuable victim first and,
// among equal victims, least valuable attacker first (MVV-LVA); then quiet
// moves in their original order. Sorts in place.
inline void order_moves(const Position& pos, std::span<Move> moves) {
    // BEGIN SOLUTION(track1): std::ranges::stable_sort with a projection that scores each move by MVV-LVA (higher first).
    auto score = [&pos](const Move& m) {
        if (!pos.is_capture(m)) return 0;
        const PieceType victim = m.flag == MoveFlag::EnPassant ? PieceType::Pawn : pos.at(m.to).type;
        return 10 * value_of(victim) - value_of(pos.at(m.from).type) + 10'000;
    };
    std::ranges::stable_sort(moves, std::greater{}, score);
    // STUB (void)pos; (void)moves;
    // END SOLUTION
}

// How many pieces of each type a side has, indexed by PieceType.
inline std::array<int, 7> piece_counts(const Position& pos, Color c) {
    std::array<int, 7> counts{};
    for (const Square s : std::views::iota(0, 64)) {
        const Piece p = pos.at(s);
        if (!p.empty() && p.color == c) ++counts[static_cast<std::size_t>(p.type)];
    }
    return counts;
}

// Material balance in centipawns from White's point of view.
inline int material_balance(const Position& pos) {
    auto value = [&pos](Square s) {
        const Piece p = pos.at(s);
        return p.color == Color::White ? value_of(p.type) : -value_of(p.type);
    };
    auto values = std::views::iota(0, 64) | std::views::transform(value);
    return std::accumulate(values.begin(), values.end(), 0);
}

}  // namespace chess
