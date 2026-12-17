/**
 * @file coach.hpp
 * @brief The coach: turns engine scores into "Best move / Good / Inaccuracy /
 *        Mistake / Blunder" and a short explanation. Pure logic, no engine and no UI.
 *
 * Idea: convert a score into a *win chance* (-1 = lost, 0 = equal, +1 = won)
 * and grade a move by how much win chance it threw away. Losing 1 pawn
 * matters a lot when equal and very little when already 9 pawns up; win
 * chance captures that, raw centipawns don't.
 */
#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "core/position.hpp"

#include "engine/uci.hpp"

namespace chess {

/**
 * @brief A score in centipawns, with mates as huge values: mate in 1 > mate
 *        in 5 > any material.
 * @param s The score.
 * @return Centipawns from the same side's view as `s`.
 */
int to_centipawns(const Score& s);

/**
 * @brief The win chance of a centipawn score: a logistic curve fitted to
 *        game results (the same model lichess uses).
 * @param centipawns The score.
 * @return -1 (lost) .. 1 (won), 0 for equal.
 */
double win_chance(int centipawns);

/**
 * @brief How good a move was, best to worst.
 *
 * Brilliant and Great are not better than Best: they are the best move (or
 * nearly) with something special about it. Brilliant: it gives up material.
 * Great: it is the only good move; every other one loses a lot.
 */
enum class Grade { Brilliant, Great, Best, Excellent, Good, Inaccuracy, Mistake, Blunder };

/** @brief Whether a grade keeps the position: a move that can be played without regret. */
inline bool is_good(Grade g) { return g <= Grade::Good; }

/**
 * @brief The grade's name for display.
 * @param g The grade.
 * @return For example "Best move" or "Mistake".
 */
std::string_view grade_name(Grade g);

/**
 * @brief The grade's annotation symbol.
 * @param g The grade.
 * @return For example "!!", "★", "?!" or "??".
 */
std::string_view grade_symbol(Grade g);

/**
 * @brief Grades a move by the win chance it gave away.
 * @param win_chance_lost How much win chance the move lost (0 .. 2).
 * @param is_best Whether it is the engine's best move (then it is Best, whatever was lost).
 * @return Best, Excellent (almost nothing lost), Good, Inaccuracy, Mistake or Blunder.
 */
Grade classify(double win_chance_lost, bool is_best);

/**
 * @brief Whether a line gives up material.
 *
 * True if the mover is at least 2 pawns down after the opponent's reply and
 * still after the next pair of moves. A line shorter than that counts only
 * if it ends in checkmate (the recapture might be just past its end). Plain
 * trades (take, take back) are not sacrifices.
 * @param pos The position before the move.
 * @param line The move, then the engine's expected replies, in UCI.
 * @return True for a sacrifice; false also if the line has an illegal move.
 */
bool is_sacrifice(const Position& pos, std::span<const std::string> line);

/**
 * @brief Raises a grade to Brilliant or Great when it deserves it.
 *
 * Best or Excellent becomes Brilliant for a sacrifice when the mover was
 * neither already winning easily nor lost; Best becomes Great when the
 * second-best move lost at least a mistake's worth of win chance.
 * @param base The grade from classify().
 * @param sacrifice Whether the move is a sacrifice (is_sacrifice()).
 * @param win_before The mover's win chance before the move (-1 .. 1).
 * @param gap_to_second Win chance between the best and second-best moves, if known.
 * @return The raised grade, or `base`.
 */
Grade special_grade(Grade base, bool sacrifice, double win_before, std::optional<double> gap_to_second);

/** @brief The coach's verdict on one move. */
struct Feedback {
    Grade grade = Grade::Good;
    std::string note;  // extra explanation for mate-related grades, may be empty
};

/**
 * @brief Grades a move from the scores before and after it.
 * @param before Score of the position before the move, from the mover's view.
 * @param after Score of the position after the move, from the *opponent's*
 *        view (it is the opponent's turn then, and engines score for the side to move).
 * @param is_best Whether the move is the engine's best move.
 * @return The grade, with a note when a mate was allowed, missed or hastened.
 */
Feedback assess_move(const Score& before, const Score& after, bool is_best);

/**
 * @brief One phrase about the position after the mover's move, from the
 *        mover's view: "you are slightly better", "roughly equal", ...
 * @param after Score after the move, from the opponent's view (as in assess_move()).
 * @return The phrase.
 */
std::string describe_position(const Score& after);

}  // namespace chess
