/**
 * @file score.hpp
 * @brief Search scores: centipawns from the side to move's point of view,
 *        with mates encoded as very large numbers that shrink with distance.
 *
 *     +MateScore - n   we mate in n plies         (n counted from the root)
 *     -MateScore + n   we are mated in n plies
 *
 * So a quicker mate is a bigger score, and the search prefers it for free.
 */
#pragma once

namespace chess::search {

/** @brief The deepest ply the search ever reaches. */
inline constexpr int MaxPly = 128;
/** @brief Beyond any real score: the initial alpha-beta window. */
inline constexpr int Infinity = 32'001;
/** @brief The score of being mate at the root (mate in 0 plies). */
inline constexpr int MateScore = 32'000;
/** @brief Any score with |score| >= MateBound is a mate score. */
inline constexpr int MateBound = MateScore - MaxPly;

/**
 * @brief The score for mating the opponent.
 * @param ply Plies from the root to the mated position.
 * @return MateScore - ply.
 */
constexpr int mate_in(int ply) { return MateScore - ply; }

/**
 * @brief The score for being mated.
 * @param ply Plies from the root to the mated position.
 * @return -MateScore + ply.
 */
constexpr int mated_in(int ply) { return -MateScore + ply; }

/**
 * @brief Whether a score means a forced mate, for either side.
 * @param score A search score.
 * @return True if |score| >= MateBound.
 */
constexpr bool is_mate(int score) { return score >= MateBound || score <= -MateBound; }

/**
 * @brief Full moves to mate, as UCI's "score mate N" wants it.
 * @param score A mate score (see is_mate()).
 * @return Positive if we mate, negative if we are mated. mate_in(1) (mate with
 *         our next move) is 1.
 */
constexpr int mate_moves(int score) { return score > 0 ? (MateScore - score + 1) / 2 : -(MateScore + score) / 2; }

}  // namespace chess::search
