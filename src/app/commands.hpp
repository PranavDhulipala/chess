#pragma once
// Undo/redo with the command pattern. Every change to a game record is a
// Command object that knows how to do itself and how to undo itself; the
// CommandHistory keeps two stacks. Only moves are commands today, but the
// history doesn't care: a "set up position" or "add comment" command would
// plug in the same way.

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "app/clock.hpp"
#include "app/coach.hpp"
#include "core/game.hpp"

namespace chess {

// What we know about one move (ply) of the game, besides the move itself.
struct PlyNote {
    std::string san;
    std::optional<Feedback> feedback;  // the coach's grade (the player's moves only), once known
    std::string best_san;              // the coach's best move in the position before
};

// Everything a command may change.
struct GameRecord {
    Game game;
    std::vector<PlyNote> notes;  // one per move of `game`
    ChessClock clock;
};

class Command {
public:
    virtual ~Command() = default;
    // Returns false (and changes nothing) if the command can't be applied.
    virtual bool execute(GameRecord& record) = 0;
    // Only called after a successful execute(), on the record as execute() left it.
    virtual void undo(GameRecord& record) = 0;
};

// Plays one move: adds it to the game and the notes, and presses the clock.
// Undo restores the clock times from before the move.
class MoveCommand final : public Command {
public:
    explicit MoveCommand(Move m) : move_(m) {}
    bool execute(GameRecord& record) override;
    void undo(GameRecord& record) override;
    const Move& move() const { return move_; }

private:
    Move move_;
    ChessClock::Snapshot clock_before_{};
};

class CommandHistory {
public:
    // Runs the command; on success it can be undone, and anything that was
    // undone before can no longer be redone (a new branch of history).
    bool execute(std::unique_ptr<Command> c, GameRecord& record);
    bool undo(GameRecord& record);
    bool redo(GameRecord& record);
    bool can_undo() const { return !done_.empty(); }
    bool can_redo() const { return !undone_.empty(); }
    void clear();

private:
    std::vector<std::unique_ptr<Command>> done_;
    std::vector<std::unique_ptr<Command>> undone_;
};

}  // namespace chess
