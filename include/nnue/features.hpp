/**
 * @file features.hpp
 * @brief The network's input features, and how a move changes them.
 *
 * A feature is "a piece of this kind stands on this square", seen from one
 * side's *perspective*: from White's perspective White's pieces are "ours";
 * from Black's perspective the board is flipped vertically (square ^ 56) and
 * Black's pieces are "ours". So both sides share one weight matrix, and the
 * network always sees the position "from below".
 *
 *   index = (relation * 6 + (type - 1)) * 64 + square'
 *   relation = 0 for our pieces, 1 for theirs; square' = flipped for Black.
 */
#pragma once

#include <array>
#include <cstdint>

#include "core/position.hpp"
#include "nnue/layout.hpp"

namespace chess::nnue {

/** @brief The accumulator slot of a perspective: 0 for White, 1 for Black. */
constexpr int perspective_index(Color c) { return c == Color::White ? 0 : 1; }

/**
 * @brief The feature index of a piece on a square, from one perspective.
 * @param perspective The side whose view it is.
 * @param p The piece; must not be empty.
 * @param s The square it stands on.
 * @return An index in 0..Inputs-1.
 */
constexpr std::uint16_t feature_index(Color perspective, Piece p, Square s) {
    const int relation = p.color == perspective ? 0 : 1;
    const int square = perspective == Color::White ? s : (s ^ 56);
    return static_cast<std::uint16_t>((relation * 6 + (static_cast<int>(p.type) - 1)) * 64 + square);
}

/** @brief The active features of a position from one perspective (one per piece). */
struct FeatureList {
    std::array<std::uint16_t, MaxActive> indices{};  // the first `size` are valid
    int size = 0;
};

/**
 * @brief Lists the features of every piece on the board.
 * @param pos The position.
 * @param perspective The side whose view it is.
 * @return One feature per piece, in square order a1..h8; at most MaxActive.
 */
FeatureList active_features(const Position& pos, Color perspective);

/**
 * @brief What a move changes on the board: pieces that appear and pieces
 *        that disappear.
 *
 * A normal move is 1 + 1, a capture 1 + 2, castling 2 + 2, a capturing
 * promotion 1 + 2.
 */
struct DirtyPieces {
    /** @brief A piece on a square. */
    struct Entry {
        Piece piece;
        Square square{};
    };
    std::array<Entry, 2> added{};    // the first n_added are valid
    std::array<Entry, 2> removed{};  // the first n_removed are valid
    int n_added = 0;
    int n_removed = 0;
};

/**
 * @brief The pieces a move adds and removes.
 * @param before The position *before* the move is played.
 * @param m A legal move in `before`.
 * @return The changes, the same for both perspectives.
 */
DirtyPieces dirty_pieces(const Position& before, const Move& m);

/** @brief The same changes as DirtyPieces, as feature indices from one perspective. */
struct FeatureDelta {
    std::array<std::uint16_t, 2> added{};    // the first n_added are valid
    std::array<std::uint16_t, 2> removed{};  // the first n_removed are valid
    int n_added = 0;
    int n_removed = 0;
};

/**
 * @brief Turns board changes into feature changes.
 * @param dirty What the move changes, from dirty_pieces().
 * @param perspective The side whose view it is.
 * @return The feature indices to add to and subtract from that side's accumulator.
 */
FeatureDelta feature_delta(const DirtyPieces& dirty, Color perspective);

}  // namespace chess::nnue
