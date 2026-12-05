#include "app/practice_view.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <string_view>

namespace chess {

std::vector<ScenarioGroup> group_scenarios(const std::vector<Scenario>& scenarios) {
    static constexpr std::array<std::string_view, 6> Order{"Basic mates",   "Stop the passed pawn", "Trap a piece",
                                                           "Hold the draw", "Opening traps",        "Variant puzzles"};
    std::vector<ScenarioGroup> groups;
    for (const std::string_view c : Order) groups.push_back({std::string(c), {}});
    for (std::size_t i = 0; i < scenarios.size(); ++i) {
        auto it = std::ranges::find(groups, scenarios[i].category, &ScenarioGroup::category);
        if (it == groups.end()) it = groups.insert(groups.end(), ScenarioGroup{scenarios[i].category, {}});
        it->indices.push_back(i);
    }
    std::erase_if(groups, [](const ScenarioGroup& g) { return g.indices.empty(); });
    return groups;
}

int move_limit(const Goal& goal) {
    if (goal.moves > 0) return goal.moves;
    int best = 0;
    for (const Goal& part : goal.parts) {
        const int m = move_limit(part);
        if (m > 0 && (best == 0 || m < best)) best = m;
    }
    return best;
}

PracticeProgress practice_progress(const Scenario& s, const Game& game) {
    // BEGIN SOLUTION(track13): Count the learner's moves (positions where the learner was to move, before a move); a line counts against its own learner moves, other goals against move_limit(); write the text.
    PracticeProgress p;
    const auto positions = game.positions();
    for (std::size_t i = 0; i < game.moves().size(); ++i)
        if (positions[i].side_to_move() == s.learner) ++p.learner_moves;

    if (const Goal* line = s.goal.find_line()) {
        // The learner's moves in the line: every other one, starting with the side to move at the start.
        const bool learner_first = game.start_position().side_to_move() == s.learner;
        const int n = static_cast<int>(line->line.size());
        p.limit = learner_first ? (n + 1) / 2 : n / 2;
        p.moves_left = std::max(0, p.limit - p.learner_moves);
        p.text = std::format("Line: move {} of {}", std::min(p.learner_moves + 1, p.limit), p.limit);
        return p;
    }
    p.limit = move_limit(s.goal);
    if (p.limit > 0) {
        p.moves_left = std::max(0, p.limit - p.learner_moves);
        p.text = std::format("{} move{} left (of {})", *p.moves_left, *p.moves_left == 1 ? "" : "s", p.limit);
    } else {
        p.text = std::format("Move {}", p.learner_moves + 1);
    }
    return p;
    // STUB (void)s; (void)game;
    // STUB return {};
    // END SOLUTION
}

void PuzzleRunScore::record(PuzzleVerdict v) {
    // BEGIN SOLUTION(track13): Solved extends the streak (and maybe the best), Wrong breaks it; Correct (the line goes on), Illegal and Ignored change nothing.
    switch (v) {
        case PuzzleVerdict::Solved:
            ++streak_;
            best_ = std::max(best_, streak_);
            last_ = v;
            break;
        case PuzzleVerdict::Wrong:
            streak_ = 0;
            last_ = v;
            break;
        case PuzzleVerdict::Correct: last_ = v; break;
        case PuzzleVerdict::Illegal:
        case PuzzleVerdict::Ignored: break;
    }
    // STUB (void)v;
    // END SOLUTION
}

std::string puzzle_run_end_reason(const PuzzleRun& run) {
    if (!run.started() || !run.finished()) return {};
    if (run.strikes() >= run.strikes_allowed()) return std::format("{} strikes", run.strikes());
    if (run.time_left() <= Millis::zero()) return "Time is up";
    return "Out of puzzles";
}

}  // namespace chess
