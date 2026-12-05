# ADR 0003: Undo/redo with the command pattern

- **Status:** accepted (track 7 v2)
- **Context:** v1 had "take back" only, implemented by calling `Game::undo()`
  and popping a parallel vector of notes in a loop; the clock (new in v2) and
  any future annotations would each need their own undo code, and redo was
  impossible because nothing remembered what was undone.

## Decision

Every change to a game record is a `Command` with `execute(GameRecord&)` and
`undo(GameRecord&)`. `GameRecord` groups what commands may change: the
`Game`, the per-ply notes and the `ChessClock`. `CommandHistory` keeps a
*done* and an *undone* stack:

- `execute` runs a command and clears the redo stack (a new branch);
- `undo` / `redo` move a command between the stacks.

`MoveCommand` snapshots the clock before the move and restores it on undo.
The controller's *take back* undoes commands until it is the player's turn
again; *redo* replays until the engine would have to move.

## Consequences

- New undoable actions (set up a position, add a comment, change the clock)
  are new classes; the history and the controller don't change.
- The engine's moves are commands too, so one history describes the game.
- Memory: one small object per ply; irrelevant for chess.
- Redo after the position changed in another way would be wrong; `redo()`
  re-executes, and if that fails (illegal now), the redo stack is dropped.

## Alternatives considered

- **Memento (snapshot the whole record per ply):** simpler undo, but each
  snapshot copies the position list; and it says nothing about *what*
  happened, which a move list and PGN export need anyway.
- **Recompute from the move list:** fine for the board, not for clocks.
