/**
 * @file positions.hpp
 * @brief Training positions from seeded random games.
 */
#pragma once

#include <vector>

#include "core/position.hpp"
#include "nnue/train/random.hpp"

namespace chess::nnue::train {

/**
 * @brief Plays random games from the start position and keeps every
 *        position reached: each game lasts a random 8 to max_plies - 1
 *        plies (or until mate or stalemate), each move is uniform among
 *        the legal ones.
 * @param count How many positions to return.
 * @param rng The random stream (advanced).
 * @param max_plies One past the longest game.
 * @return Exactly `count` positions.
 */
std::vector<Position> random_positions(std::size_t count, Rng& rng, int max_plies = 80);

}  // namespace chess::nnue::train
