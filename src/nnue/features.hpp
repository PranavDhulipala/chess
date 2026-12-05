#pragma once
// Input features of the network (track 10).
//
// A feature is "a piece of this kind stands on this square", seen from one
// side's *perspective*: from White's perspective White's pieces are "ours";
// from Black's perspective the board is flipped vertically (square ^ 56) and
// Black's pieces are "ours". So both sides share one weight matrix, and the
// network always sees the position "from below".
//
//   index = (relation * 6 + (type - 1)) * 64 + square'
//   relation = 0 for our pieces, 1 for theirs; square' = flipped for Black.

#include <array>
#include <cstdint>

#include "core/position.hpp"
#include "nnue/layout.hpp"

namespace chess::nnue {

constexpr int perspective_index(Color c) { return c == Color::White ? 0 : 1; }

constexpr std::uint16_t feature_index(Color perspective, Piece p, Square s) {
    // BEGIN SOLUTION(track10): The feature index of piece p on square s, seen from `perspective`.
    const int relation = p.color == perspective ? 0 : 1;
    const int square = perspective == Color::White ? s : (s ^ 56);
    return static_cast<std::uint16_t>((relation * 6 + (static_cast<int>(p.type) - 1)) * 64 + square);
    // STUB (void)perspective; (void)p; (void)s;
    // STUB return 0;
    // END SOLUTION
}

// The active features of a position from one perspective (one per piece).
struct FeatureList {
    std::array<std::uint16_t, MaxActive> indices{};
    int size = 0;
};
FeatureList active_features(const Position& pos, Color perspective);

// What a move changes on the board: pieces that appear and pieces that
// disappear. A normal move is 1 + 1, a capture 1 + 2, castling 2 + 2, a
// capturing promotion 1 + 2.
struct DirtyPieces {
    struct Entry {
        Piece piece;
        Square square;
    };
    std::array<Entry, 2> added{};
    std::array<Entry, 2> removed{};
    int n_added = 0;
    int n_removed = 0;
};
// `before` is the position *before* the move is played.
DirtyPieces dirty_pieces(const Position& before, const Move& m);

// The same changes as feature indices, from one perspective.
struct FeatureDelta {
    std::array<std::uint16_t, 2> added{};
    std::array<std::uint16_t, 2> removed{};
    int n_added = 0;
    int n_removed = 0;
};
FeatureDelta feature_delta(const DirtyPieces& dirty, Color perspective);

}  // namespace chess::nnue
