#pragma once
// What the Practice screen shows (track 13, part 2), without Qt: the
// scenario list in teaching order, a scenario's progress ("3 moves left"),
// and the score of a puzzle run (solved, streak, strikes).
//
//   for (const ScenarioGroup& g : group_scenarios(scenarios)) ...   // a tree: category -> scenarios
//   PracticeProgress p = practice_progress(controller.scenario(), controller.game());
//   PuzzleRunScore score;  score.record(run.play(m));                // streaks

#include <optional>
#include <string>
#include <vector>

#include "app/practice.hpp"
#include "app/puzzle_run.hpp"

namespace chess {

struct ScenarioGroup {
    std::string category;
    std::vector<std::size_t> indices;  // into the scenario list, in file order
};
// The categories in teaching order: Basic mates, Stop the passed pawn, Trap
// a piece, Hold the draw, Opening traps, Variant puzzles; any other category
// after them, in the order it first appears.
std::vector<ScenarioGroup> group_scenarios(const std::vector<Scenario>& scenarios);

// The move limit of a goal: its own, or for AllOf the tightest of its parts (0: none).
int move_limit(const Goal& goal);

struct PracticeProgress {
    int learner_moves = 0;              // moves the learner has played
    int limit = 0;                      // 0: no limit
    std::optional<int> moves_left;      // limit - learner_moves, when there is a limit
    std::string text;                   // "3 moves left (of 6)", "Line: move 2 of 4", "Move 5"
};
PracticeProgress practice_progress(const Scenario& s, const Game& game);

// A puzzle run's score: PuzzleRun counts solved puzzles and strikes; this
// adds the streak (solved in a row) and the best streak.
class PuzzleRunScore {
public:
    void record(PuzzleVerdict v);
    void reset() { *this = {}; }
    int streak() const { return streak_; }
    int best_streak() const { return best_; }
    std::optional<PuzzleVerdict> last() const { return last_; }  // the last verdict that counted

private:
    int streak_ = 0;
    int best_ = 0;
    std::optional<PuzzleVerdict> last_;
};

// "Time is up", "3 strikes", "Out of puzzles" (empty while it runs).
std::string puzzle_run_end_reason(const PuzzleRun& run);

}  // namespace chess
