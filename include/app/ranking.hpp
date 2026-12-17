/**
 * @file ranking.hpp
 * @brief "Rank all moves": turns a MultiPV search into a list of every legal
 *        move, best first, each graded like the coach grades a move.
 */
#pragma once

#include <optional>
#include <vector>

#include "app/coach.hpp"
#include "core/position.hpp"
#include "engine/engine.hpp"

namespace chess {

/** @brief One legal move with its score and grade. */
struct RankedMove {
    Move move;
    std::optional<Score> score;  // nullopt: the engine reported no line for this move
    Grade grade = Grade::Good;
};

/**
 * @brief Ranks every legal move of a position.
 * @param pos The position.
 * @param result A MultiPV search of `pos`; each line's first move is the move it scores.
 * @return Scored moves first, best to worst (stable for equal scores), then
 *         the moves the engine did not score, in move-generation order,
 *         graded Good.
 */
std::vector<RankedMove> rank_moves(const Position& pos, const SearchResult& result);

}  // namespace chess
