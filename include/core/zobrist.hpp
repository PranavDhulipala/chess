/**
 * @file zobrist.hpp
 * @brief Zobrist hashing keys, generated at compile time.
 *
 * A position's hash is the XOR of one random 64-bit key per (piece, square),
 * plus keys for the side to move, the castling rights and the en passant
 * file. XOR is its own inverse, so making a move updates the hash in a few
 * XORs instead of recomputing it from scratch.
 *
 * The keys come from a constexpr PRNG with a fixed seed, so every build on
 * every platform gets the same keys and there is no startup cost.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "core/types.hpp"

namespace chess::zobrist {

/**
 * @brief SplitMix64: a tiny, high-quality generator, good enough for hash keys.
 * @param state The generator state; advanced by each call.
 * @return The next pseudo-random 64-bit value.
 */
constexpr std::uint64_t splitmix64(std::uint64_t& state) {
    std::uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

/** @brief Every Zobrist key. */
struct Keys {
    std::array<std::array<std::uint64_t, 64>, 12> piece{};  // [color * 6 + type - 1][square]
    std::uint64_t black_to_move = 0;
    std::array<std::uint64_t, 16> castling{};  // indexed by the castling-rights bit set; [0] stays 0
    std::array<std::uint64_t, 8> en_passant_file{};
};

/**
 * @brief Generates all keys at compile time.
 * @param seed The PRNG seed; changing it changes every hash.
 * @return The keys.
 */
consteval Keys make_keys(std::uint64_t seed) {
    Keys k;
    for (auto& per_square : k.piece)
        for (auto& key : per_square) key = splitmix64(seed);
    k.black_to_move = splitmix64(seed);
    for (std::size_t i = 1; i < k.castling.size(); ++i) k.castling[i] = splitmix64(seed);
    for (auto& key : k.en_passant_file) key = splitmix64(seed);
    return k;
}

/** @brief The keys every Position hash uses. */
inline constexpr Keys keys = make_keys(0xC4E55C99ULL);

/**
 * @brief The key of a piece on a square.
 * @param p A non-empty piece; an empty one indexes out of range.
 * @param s A square in 0..63.
 * @return The key to XOR in when `p` appears on or leaves `s`.
 */
constexpr std::uint64_t piece(Piece p, Square s) {
    const auto index = static_cast<std::size_t>(std::to_underlying(p.color)) * 6 + std::to_underlying(p.type) - 1;
    return keys.piece[index][static_cast<std::size_t>(s)];
}
/**
 * @brief The key of a set of castling rights.
 * @param rights A bitwise OR of CastlingRights flags.
 * @return The key; 0 when there are no rights.
 */
constexpr std::uint64_t castling(std::uint8_t rights) { return keys.castling[rights & 15]; }
/**
 * @brief The key of an en passant square; only its file matters.
 * @param s The en passant square, or NoSquare.
 * @return The file's key, or 0 for NoSquare.
 */
constexpr std::uint64_t en_passant(Square s) { return s == NoSquare ? 0 : keys.en_passant_file[static_cast<std::size_t>(file_of(s))]; }

}  // namespace chess::zobrist
