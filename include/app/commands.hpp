/**
 * @file commands.hpp
 * @brief Undo/redo: every move is a MoveCommand that knows how to play itself
 *        and how to take itself back; a CommandHistory keeps two stacks of them.
 */
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "app/clock.hpp"
#include "app/coach.hpp"
#include "core/game.hpp"

namespace chess {

/** @brief What is known about one move (ply) of the game, besides the move itself. */
struct PlyNote {
    std::string san;
    std::optional<Feedback> feedback;  // the coach's grade (the player's moves only), once known
    std::string best_san;              // the coach's best move in the position before
    bool by_engine = false;            // the engine played it (so it isn't graded)
};

/** @brief Everything a command may change. */
struct GameRecord {
    Game game;
    std::vector<PlyNote> notes;  // one per move of `game`
    ChessClock clock;
};

/**
 * @brief Plays one move: adds it to the game and the notes, and presses the
 *        clock. Undo restores the clock times from before the move.
 */
class MoveCommand {
public:
    /**
     * @brief Creates the command; nothing is played until execute().
     * @param m The move.
     * @param by_engine True if the engine plays it (it won't be graded).
     */
    explicit MoveCommand(Move m, bool by_engine = false) : move_(m), by_engine_(by_engine) {}
    /**
     * @brief Plays the move on the record.
     * @param record The record to change.
     * @return False, with the record unchanged, if the move is illegal.
     */
    bool execute(GameRecord& record);
    /**
     * @brief Takes the move back.
     * @param record The record to change.
     * @note Only valid after a successful execute(), on the record as execute() left it.
     */
    void undo(GameRecord& record);
    /** @brief The move. */
    const Move& move() const { return move_; }

private:
    Move move_;
    bool by_engine_ = false;
    ChessClock::Snapshot clock_before_{};
};

/** @brief The done and undone moves of a game, for undo and redo. */
class CommandHistory {
public:
    /**
     * @brief Runs a command. On success it can be undone, and anything undone
     *        before can no longer be redone (a new branch of history).
     * @param c The command.
     * @param record The record to change.
     * @return False if the command failed (nothing changes).
     */
    bool execute(MoveCommand c, GameRecord& record);
    /**
     * @brief Takes back the last command.
     * @param record The record to change.
     * @return False if there is nothing to undo.
     */
    bool undo(GameRecord& record);
    /**
     * @brief Runs the last undone command again.
     * @param record The record to change.
     * @return False if there is nothing to redo, or the record no longer fits
     *         the history (then the redo stack is dropped).
     */
    bool redo(GameRecord& record);
    /** @brief Whether undo() would do something. */
    bool can_undo() const { return !done_.empty(); }
    /** @brief Whether redo() would do something. */
    bool can_redo() const { return !undone_.empty(); }
    /** @brief Forgets all commands, done and undone. */
    void clear();

private:
    std::vector<MoveCommand> done_;
    std::vector<MoveCommand> undone_;
};

}  // namespace chess
