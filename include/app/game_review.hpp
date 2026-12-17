/**
 * @file game_review.hpp
 * @brief Game review: every move of a finished game graded, an accuracy per
 *        side and the moments that decided it. Pure logic, no engine and no UI.
 *
 * The coach grades your moves while you play; a review grades both sides'
 * moves afterwards, from the same analyses (the position before each move
 * and the one after it). review_move() is the one grading rule both use.
 */
#pragma once

#include <array>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "app/coach.hpp"
#include "core/position.hpp"
#include "engine/engine.hpp"

namespace chess {

/** @brief The verdict on one move, with what the engine would have played and what follows it. */
struct MoveReview {
    Feedback feedback;                  // the grade, and a note for mates, sacrifices and only moves
    std::string best_san;               // the engine's best move in the position before (SAN)
    std::string best_uci;               // the same move in UCI ("" if the position had no analysis line)
    double win_lost = 0;                // win chance the move gave away (0 .. 2), as in classify()
    std::vector<std::string> what_next; // the engine's expected line after the move (UCI): "what happens"
};

/**
 * @brief Grades one move from the analyses of the positions before and after it.
 * @param before The position before the move.
 * @param move The move played.
 * @param pre The analysis of `before`; with a second line, an only move can be Great.
 * @param post The analysis of the position after the move.
 * @return The review, or nullopt if either analysis has no score or no best move.
 */
std::optional<MoveReview> review_move(const Position& before, const Move& move, const SearchResult& pre, const SearchResult& post);

/**
 * @brief How accurate a move was, from the win chance it gave away.
 *
 * The lichess formula: 100 for no loss, falling off quickly, about 50 for a
 * loss of a third of the win chance.
 * @param win_lost The win chance given away (0 .. 2).
 * @return 0 .. 100.
 */
double move_accuracy(double win_lost);

/** @brief A finished review: per side, an accuracy and how many moves got each grade. */
struct ReviewSummary {
    std::array<std::optional<double>, 2> accuracy{};  // by Color; nullopt if the side made no graded move
    std::array<std::array<int, 8>, 2> counts{};        // by Color, then by Grade
    std::vector<std::size_t> key_moments;              // plies graded Brilliant, Great, Mistake or Blunder, in order
};

/**
 * @brief Sums up a game's reviews.
 * @param plies One entry per move of the game; nullopt where a move couldn't be graded.
 * @param first_mover The side that played plies[0].
 * @return The accuracies, grade counts and key moments.
 */
ReviewSummary summarize(std::span<const std::optional<MoveReview>> plies, Color first_mover);

}  // namespace chess
