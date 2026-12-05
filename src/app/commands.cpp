#include "app/commands.hpp"

#include "core/notation.hpp"

namespace chess {

bool MoveCommand::execute(GameRecord& record) {
    // BEGIN SOLUTION(track7): Remember the clock, play the move (fail if illegal), add a note with its SAN, press the clock.
    const Position before = record.game.position();
    clock_before_ = record.clock.snapshot();
    if (!record.game.play(move_)) return false;
    record.notes.push_back({to_san(before, move_), std::nullopt, {}});
    record.clock.press();
    return true;
    // STUB return false;
    // END SOLUTION
}

void MoveCommand::undo(GameRecord& record) {
    // BEGIN SOLUTION(track7): Take the move back, drop its note, restore the clock.
    record.game.undo();
    record.notes.pop_back();
    record.clock.restore(clock_before_);
    // END SOLUTION
}

bool CommandHistory::execute(std::unique_ptr<Command> c, GameRecord& record) {
    // BEGIN SOLUTION(track7): Run the command; on success push it on the done stack and forget the redo stack.
    if (!c->execute(record)) return false;
    done_.push_back(std::move(c));
    undone_.clear();
    return true;
    // STUB return false;
    // END SOLUTION
}

bool CommandHistory::undo(GameRecord& record) {
    // BEGIN SOLUTION(track7): Undo the latest command and move it to the redo stack.
    if (done_.empty()) return false;
    done_.back()->undo(record);
    undone_.push_back(std::move(done_.back()));
    done_.pop_back();
    return true;
    // STUB return false;
    // END SOLUTION
}

bool CommandHistory::redo(GameRecord& record) {
    // BEGIN SOLUTION(track7): Re-run the most recently undone command and move it back to the done stack.
    if (undone_.empty()) return false;
    if (!undone_.back()->execute(record)) {
        undone_.clear();  // the record changed under us: this history is no longer valid
        return false;
    }
    done_.push_back(std::move(undone_.back()));
    undone_.pop_back();
    return true;
    // STUB return false;
    // END SOLUTION
}

void CommandHistory::clear() {
    done_.clear();
    undone_.clear();
}

}  // namespace chess
