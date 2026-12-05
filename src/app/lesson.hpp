#pragma once
// A lesson: a position plus either a line of moves to find (openings, named
// moves, tactics) or the goal "checkmate in one". Loaded from lessons.json.

#include <string>
#include <vector>

#include "core/types.hpp"

namespace chess {

struct Lesson {
    std::string category;          // "Tactics"
    std::string name;              // "Fork (knight)"
    std::string fen;
    Color learner = Color::White;  // the side the learner plays
    std::vector<std::string> line; // UCI moves, both sides; empty for mate lessons
    bool goal_mate = false;        // "find checkmate in one"
    std::string text;              // instructions (simple HTML)
    std::string done;              // explanation shown when solved (simple HTML)
};

}  // namespace chess
