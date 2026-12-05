#pragma once
// "Rank all moves": turns a MultiPV search into a list of every legal move,
// best first, each graded like the coach grades a move. Pure function.

#include <optional>
#include <vector>

#include "app/coach.hpp"
#include "core/position.hpp"
#include "engine/engine.hpp"

namespace chess {

struct RankedMove {
    Move move;
    std::optional<Score> score;  // nullopt: the engine reported no line for this move
    Grade grade = Grade::Good;
};

// Scored moves first, best to worst (stable for equal scores), then the
// moves the engine did not score, in move-generation order.
std::vector<RankedMove> rank_moves(const Position& pos, const SearchResult& result);

}  // namespace chess
