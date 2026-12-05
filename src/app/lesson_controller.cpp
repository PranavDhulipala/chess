#include "app/lesson_controller.hpp"

#include <algorithm>

#include "core/notation.hpp"

namespace chess {

std::optional<Move> find_mate_in_one(const Position& pos) {
    // BEGIN SOLUTION(track7): Try every legal move: the one after which the opponent is in check with no legal moves is mate.
    for (const Move& m : pos.legal_moves()) {
        const Position after = pos.after(m);
        if (after.in_check() && after.legal_moves().empty()) return m;
    }
    return std::nullopt;
    // STUB return std::nullopt;
    // END SOLUTION
}

LessonController::LessonController(std::vector<Lesson> lessons, Executor& executor, Millis opponent_delay)
    : lessons_(std::move(lessons)), executor_(executor), opponent_delay_(opponent_delay) {}

bool LessonController::start(int index) {
    if (index < 0 || index >= static_cast<int>(lessons_.size())) return false;
    auto pos = Position::from_fen(lessons_[static_cast<std::size_t>(index)].fen);
    if (!pos) return false;
    ++generation_;
    index_ = index;
    game_ = Game(*pos);
    step_ = 0;
    busy_ = done_ = false;
    hint_step_ = 0;
    auto_play();
    changed();
    return true;
}

void LessonController::stop() {
    ++generation_;
    index_.reset();
    busy_ = done_ = false;
    changed();
}

bool LessonController::can_move() const {
    return active() && !done_ && !busy_ && game_.position().side_to_move() == lesson().learner;
}

LessonMoveResult LessonController::play(const Move& m) {
    if (!can_move()) return {};
    const Position before = game_.position();
    const Position after = before.after(m);
    LessonMoveResult r{LessonVerdict::WrongMove, to_san(before, m), after.in_check()};
    // BEGIN SOLUTION(track7): Mate lessons: any mating move solves it. Line lessons: the next move of the line is Correct (then the opponent answers) or Solved at the end of the line.
    const Lesson& l = lesson();
    if (l.goal_mate) {
        if (!after.in_check() || !after.legal_moves().empty()) {
            r.verdict = LessonVerdict::NotMate;
            return r;
        }
        game_.play(m);
        complete();
        changed();
        r.verdict = LessonVerdict::Solved;
        return r;
    }
    if (step_ >= l.line.size() || to_uci(m) != l.line[step_]) return r;
    game_.play(m);
    ++step_;
    hint_step_ = 0;
    auto_play();
    r.verdict = done_ ? LessonVerdict::Solved : LessonVerdict::Correct;
    changed();
    return r;
    // STUB return r;
    // END SOLUTION
}

void LessonController::auto_play() {
    const Lesson& l = lesson();
    if (!l.line.empty() && step_ < l.line.size() && game_.position().side_to_move() != l.learner) {
        busy_ = true;
        executor_.post_after(opponent_delay_, [this, gen = generation_] {
            if (gen != generation_ || !active()) return;
            game_.play_uci(lesson().line[step_]);
            ++step_;
            hint_step_ = 0;
            auto_play();
            changed();
        });
        return;
    }
    busy_ = false;
    if (!l.line.empty() && step_ >= l.line.size()) complete();
}

void LessonController::complete() {
    done_ = true;
    busy_ = false;
    if (listener_) listener_->lesson_completed(lesson());
}

std::optional<Hint> LessonController::hint() {
    if (!can_move()) return std::nullopt;
    const Lesson& l = lesson();
    const Position& pos = game_.position();
    std::optional<Move> m;
    if (step_ < l.line.size()) m = parse_uci(pos, l.line[step_]);
    else if (l.goal_mate) m = find_mate_in_one(pos);
    if (!m) return std::nullopt;
    hint_step_ = std::min(hint_step_ + 1, 2);
    Hint h{.from = m->from, .to = std::nullopt, .san = {}, .step = hint_step_};
    if (hint_step_ == 2) {
        h.to = m->to;
        h.san = to_san(pos, *m);
    }
    return h;
}

void LessonController::changed() {
    if (listener_) listener_->lesson_changed();
}

}  // namespace chess
