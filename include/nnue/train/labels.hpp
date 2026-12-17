/**
 * @file labels.hpp
 * @brief The default labeller: a tiny material + piece-square evaluation.
 *
 * Deliberately simple and instant, so a training set of any size is labelled
 * in no time. It is not PeSTO and not strong: a network trained on it learns
 * "count the material, like the centre, push pawns". Better labels (a search,
 * Stockfish) are a matter of the data, not of the trainer.
 */
#pragma once

#include "core/position.hpp"

namespace chess::nnue::train {

/**
 * @brief Material plus piece-square bonuses, in centipawns.
 * @param pos The position.
 * @return The score from the side to move's view.
 * @note Values P N B R Q K = 100 320 330 500 900 0. With
 *       centre(sq) = min(file, 7 - file) + min(rank, 7 - rank) (0 in a corner,
 *       6 in the middle) and rank counted from the piece owner's side:
 *       pawn +6 per rank advanced, knight 6 centre - 20, bishop 3 centre,
 *       rook 0, queen 1 centre, king -4 centre (stay home).
 */
int material_pst_eval(const Position& pos);

}  // namespace chess::nnue::train
