#pragma once
// Track 13: evaluation terms for the variants, added on top of PeSTO.
//
// PeSTO knows standard chess only. Each variant changes what matters:
//
//   King of the Hill  how close each king is to the centre (and whether the
//                     way there is safe)
//   Three-check       checks already given (the third one wins), and how
//                     open each king is to new checks
//   Crazyhouse        the pieces in hand (worth about a piece on the board,
//                     more when the enemy king is exposed)
//   Atomic            pieces next to the enemy king threaten to blow it up;
//                     our own pieces next to our king are a liability
//   Chess960          nothing extra
//
// Centipawns, from the side to move's point of view, like Evaluator.

#include "core/position.hpp"

namespace chess::search {

int variant_bonus(const Position& pos);

}  // namespace chess::search
