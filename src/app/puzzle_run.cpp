#include "app/puzzle_run.hpp"

#include <algorithm>

#include "app/json.hpp"
#include "app/lesson_controller.hpp"
#include "core/notation.hpp"

namespace chess {

std::expected<std::vector<Lesson>, std::string> parse_lessons(std::string_view json) {
    auto doc = parse_json(json);
    if (!doc) return std::unexpected("lessons.json: " + doc.error());
    if (!doc->is_array()) return std::unexpected(std::string("lessons.json: expected an array"));
    std::vector<Lesson> lessons;
    for (const Json& o : doc->items()) {
        Lesson l;
        l.category = o["category"].string();
        l.name = o["name"].string();
        l.fen = o["fen"].string();
        l.learner = o["learner"].string() == "black" ? Color::Black : Color::White;
        for (const Json& m : o["line"].items()) l.line.push_back(m.string());
        l.goal_mate = o["goal"].string() == "mate";
        l.text = o["text"].string();
        l.done = o["done"].string();
        if (auto p = Position::from_fen(l.fen); !p) return std::unexpected("lesson '" + l.name + "': " + p.error());
        if (!l.goal_mate && l.line.empty()) return std::unexpected("lesson '" + l.name + "' has no moves and no goal");
        lessons.push_back(std::move(l));
    }
    return lessons;
}

std::vector<Lesson> puzzles_from(const std::vector<Lesson>& lessons) {
    std::vector<Lesson> out;
    std::ranges::copy_if(lessons, std::back_inserter(out),
                         [](const Lesson& l) { return l.category == "Tactics" || l.category == "Checkmates"; });
    return out;
}

PuzzleRun::PuzzleRun(std::vector<Lesson> puzzles, Millis duration, const ClockSource& clock, int strikes_allowed)
    : puzzles_(std::move(puzzles)), duration_(duration), clock_(clock), strikes_allowed_(strikes_allowed) {}

void PuzzleRun::start() {
    started_ = true;
    started_at_ = clock_.now();
    index_ = 0;
    solved_ = strikes_ = 0;
    step_ = 0;
    if (!puzzles_.empty()) pos_ = *Position::from_fen(puzzles_.front().fen);
}

Millis PuzzleRun::time_left() const {
    if (!started_) return duration_;
    const auto used = std::chrono::duration_cast<Millis>(clock_.now() - started_at_);
    return std::max(Millis::zero(), duration_ - used);
}

bool PuzzleRun::finished() const {
    return started_ && (time_left() <= Millis::zero() || strikes_ >= strikes_allowed_ || index_ >= puzzles_.size());
}

const Lesson* PuzzleRun::current() const { return started_ && !finished() ? &puzzles_[index_] : nullptr; }

void PuzzleRun::next_puzzle() {
    ++index_;
    step_ = 0;
    if (index_ < puzzles_.size()) pos_ = *Position::from_fen(puzzles_[index_].fen);
}

PuzzleVerdict PuzzleRun::play(const Move& m) {
    // BEGIN SOLUTION(track13): Ignore moves once the run is over; an illegal move costs nothing; a mate puzzle wants any mating move; a line puzzle wants the line's move (then the reply is played at once); a wrong move is a strike and the next puzzle comes up.
    const Lesson* puzzle = current();
    if (!puzzle) return PuzzleVerdict::Ignored;
    const auto legal = pos_.legal_moves();
    if (std::ranges::find(legal, m) == legal.end()) return PuzzleVerdict::Illegal;

    bool right = false;
    if (puzzle->goal_mate) {
        const Position after = pos_.after(m);
        right = after.in_check() && after.legal_moves().empty();
    } else {
        right = step_ < puzzle->line.size() && to_uci(m) == puzzle->line[step_];
    }
    if (!right) {
        ++strikes_;
        next_puzzle();
        return PuzzleVerdict::Wrong;
    }
    pos_.make_move(m);
    ++step_;
    if (!puzzle->goal_mate && step_ < puzzle->line.size()) {
        // The opponent's reply, then the learner again.
        if (const auto reply = parse_uci(pos_, puzzle->line[step_])) pos_.make_move(*reply);
        ++step_;
        if (step_ < puzzle->line.size()) return PuzzleVerdict::Correct;
    }
    ++solved_;
    next_puzzle();
    return PuzzleVerdict::Solved;
    // STUB (void)m;
    // STUB return PuzzleVerdict::Ignored;
    // END SOLUTION
}

}  // namespace chess
