#pragma once
// The coach: turns engine scores into "Best move / Good / Inaccuracy /
// Mistake / Blunder" and a short explanation. Pure logic, no engine and no UI.
//
// Idea: convert a score into a *win chance* (-1 = lost, 0 = equal, +1 = won)
// and grade a move by how much win chance it threw away. Losing 1 pawn
// matters a lot when equal and very little when already 9 pawns up; win
// chance captures that, raw centipawns don't.

#include <string>
#include <string_view>

#include "engine/uci.hpp"

namespace chess {

// Mates become huge centipawn values: mate in 1 > mate in 5 > any material.
int to_centipawns(const Score& s);

// Logistic curve fitted to game results (the same model lichess uses).
double win_chance(int centipawns);

enum class Grade { Best, Good, Inaccuracy, Mistake, Blunder };
std::string_view grade_name(Grade g);    // "Mistake"
std::string_view grade_symbol(Grade g);  // "?"

// `win_chance_lost`: how much win chance the move gave away (0 .. 2).
Grade classify(double win_chance_lost, bool is_best);

struct Feedback {
    Grade grade = Grade::Good;
    std::string note;  // extra explanation for mate-related grades, may be empty
};

// Grades a move.
//   before: score of the position before the move, from the mover's view
//   after:  score of the position after the move, from the *opponent's* view
//           (it is the opponent's turn then, and engines score for the side to move)
//   is_best: the move is the engine's best move
Feedback assess_move(const Score& before, const Score& after, bool is_best);

// One phrase about the position after the mover's move, from the mover's
// view: "you are slightly better", "roughly equal", ...
std::string describe_position(const Score& after);

}  // namespace chess
