#pragma once
// Puzzles from the lessons (track 13), and the timed puzzle run: solve as
// many as you can in N minutes; a wrong move is a strike, and three strikes
// end the run. Time comes from a ClockSource (track 7), so tests move it by
// hand with ManualClock.
//
//   PuzzleRun run(puzzles_from(lessons), 3min, clock);
//   run.start();
//   auto r = run.play(move);   // Correct (line goes on), Solved, Wrong (a strike)
//   run.finished();            // time up, out of strikes, or out of puzzles

#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/clock.hpp"
#include "app/lesson.hpp"
#include "core/position.hpp"

namespace chess {

// Reads lessons.json without Qt (the same format as src/ui/lesson_loader.cpp).
std::expected<std::vector<Lesson>, std::string> parse_lessons(std::string_view json);

// The lessons that make good puzzles: tactics and checkmates.
std::vector<Lesson> puzzles_from(const std::vector<Lesson>& lessons);

enum class PuzzleVerdict : std::uint8_t {
    Ignored,  // the run is over (or not started)
    Illegal,  // not a legal move (no strike)
    Correct,  // right, and the puzzle goes on (the reply is already played)
    Solved,   // right, and the puzzle is done: the next one is up
    Wrong,    // a strike; the next puzzle is up
};

class PuzzleRun {
public:
    PuzzleRun(std::vector<Lesson> puzzles, Millis duration, const ClockSource& clock, int strikes_allowed = 3);

    void start();
    PuzzleVerdict play(const Move& m);

    bool started() const { return started_; }
    bool finished() const;
    Millis time_left() const;
    int solved() const { return solved_; }
    int strikes() const { return strikes_; }
    int strikes_allowed() const { return strikes_allowed_; }

    // The puzzle being solved (nullptr when finished), and where it stands now.
    const Lesson* current() const;
    const Position& position() const { return pos_; }

private:
    void next_puzzle();

    std::vector<Lesson> puzzles_;
    Millis duration_;
    const ClockSource& clock_;
    int strikes_allowed_;

    bool started_ = false;
    ClockSource::TimePoint started_at_{};
    std::size_t index_ = 0;
    std::size_t step_ = 0;  // next move of the current puzzle's line
    Position pos_;
    int solved_ = 0;
    int strikes_ = 0;
};

}  // namespace chess
