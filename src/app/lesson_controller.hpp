#pragma once
// LessonController: runs one lesson at a time, without Qt. The learner plays
// the moves of the lesson's line (the opponent's replies are played
// automatically after a short pause) or, in "mate in one" lessons, any move
// that mates. Same threading rule as GameController: one owner thread, delays
// go through the Executor.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "app/clock.hpp"
#include "app/executor.hpp"
#include "app/hint.hpp"
#include "app/lesson.hpp"
#include "core/game.hpp"

namespace chess {

// The move that checkmates at once, if there is one.
std::optional<Move> find_mate_in_one(const Position& pos);

enum class LessonVerdict {
    Ignored,    // not the learner's turn (or no lesson)
    Correct,    // the right move; the lesson goes on
    Solved,     // the right move, and the lesson is complete
    WrongMove,  // not the move of the line
    NotMate,    // a mate lesson, and this move doesn't mate
};

struct LessonMoveResult {
    LessonVerdict verdict = LessonVerdict::Ignored;
    std::string san;          // the move the learner tried
    bool gives_check = false;
};

class LessonListener {
public:
    virtual ~LessonListener() = default;
    virtual void lesson_changed() {}                       // started, stopped, a move was played, busy changed
    virtual void lesson_completed(const Lesson& /*l*/) {}
};

class LessonController {
public:
    LessonController(std::vector<Lesson> lessons, Executor& executor, Millis opponent_delay = Millis(600));

    void set_listener(LessonListener* l) { listener_ = l; }
    const std::vector<Lesson>& lessons() const { return lessons_; }

    bool start(int index);   // false if there is no such lesson or its FEN is broken
    void stop();             // back to the list

    bool active() const { return index_.has_value(); }
    int index() const { return index_.value_or(-1); }
    const Lesson& lesson() const { return lessons_.at(static_cast<std::size_t>(*index_)); }
    const Game& game() const { return game_; }
    bool busy() const { return busy_; }   // the opponent is about to move
    bool done() const { return done_; }
    bool can_move() const;

    LessonMoveResult play(const Move& m);
    std::optional<Hint> hint();          // first the piece, then the move

private:
    void auto_play();
    void complete();
    void changed();

    std::vector<Lesson> lessons_;
    Executor& executor_;
    Millis opponent_delay_;
    LessonListener* listener_ = nullptr;

    std::optional<int> index_;
    Game game_;
    std::size_t step_ = 0;     // next move of the lesson's line
    bool busy_ = false;
    bool done_ = false;
    int hint_step_ = 0;
    std::uint64_t generation_ = 0;  // a pending opponent move belongs to this lesson run
};

}  // namespace chess
