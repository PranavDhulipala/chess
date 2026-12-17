/**
 * @file commands.cpp
 * @brief MoveCommand and CommandHistory: playing and taking back moves.
 */
#include "app/commands.hpp"

#include "core/notation.hpp"

namespace chess {

bool MoveCommand::execute(GameRecord& record) {
    const Position before = record.game.position();
    clock_before_ = record.clock.snapshot();
    if (!record.game.play(move_)) return false;
    record.notes.push_back({to_san(before, move_), std::nullopt, {}, by_engine_});
    record.clock.press();
    return true;
}

void MoveCommand::undo(GameRecord& record) {
    record.game.undo();
    record.notes.pop_back();
    record.clock.restore(clock_before_);
}

bool CommandHistory::execute(MoveCommand c, GameRecord& record) {
    if (!c.execute(record)) return false;
    done_.push_back(c);
    undone_.clear();
    return true;
}

bool CommandHistory::undo(GameRecord& record) {
    if (done_.empty()) return false;
    done_.back().undo(record);
    undone_.push_back(done_.back());
    done_.pop_back();
    return true;
}

bool CommandHistory::redo(GameRecord& record) {
    if (undone_.empty()) return false;
    if (!undone_.back().execute(record)) {
        undone_.clear();  // the record changed under us: this history is no longer valid
        return false;
    }
    done_.push_back(undone_.back());
    undone_.pop_back();
    return true;
}

void CommandHistory::clear() {
    done_.clear();
    undone_.clear();
}

}  // namespace chess
