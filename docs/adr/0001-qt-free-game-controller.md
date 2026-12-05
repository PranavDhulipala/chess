# ADR 0001: Game logic lives in a Qt-free `GameController`

- **Status:** accepted (track 7 v2)
- **Context:** In v1 all play logic (whose turn it is, engine requests, take
  back, hints, game over, coach grading) lived in `MainWindow`, mixed with
  widget code. It could only be tested by clicking, and every feature added
  another boolean (`over_`, `engine_thinking_`, ...) whose combinations were
  never written down.

## Decision

Move the game into `chess::GameController` in `src/app/`, which depends on
`core` and `engine` only. It has:

- an explicit state enum (`Idle`, `PlayerToMove`, `EngineThinking`,
  `CoachAnalysing`, `GameOver`) and one function, `can_transition()`, that
  lists the allowed transitions; `set_state()` refuses (and asserts on)
  anything else;
- commands (`new_game`, `play`, `undo`, `redo`, `hint`, `offer_draw`,
  `resign`, `pause`, `resume`, `tick`) and read-only queries;
- a `GameListener` observer interface for notifications.

`MainWindow` keeps only presentation state (which ply is being reviewed,
board orientation, highlighted squares, the position editor's scratch board)
and turns notifications into widget updates. `LessonController` does the same
for lessons.

## Consequences

- The game is unit-tested with `ManualEngine` and a hand-drained executor:
  over 30 tests run in milliseconds, without a display, and spell out
  interleavings (an engine answer arriving after an undo) that are hard to
  produce by hand.
- Illegal states are visible in one table instead of being implied by
  booleans.
- A second front end (a terminal UI, a network client in track 8) can reuse
  the controller.
- Cost: an extra layer of indirection, and notifications must be designed:
  listeners may *read* the controller during a notification but must not
  issue commands from inside one (re-entrancy).

## Alternatives considered

- **`QStateMachine` / Qt SCXML:** declarative and visual, but drags Qt into
  `app` and makes the logic untestable without Qt; also removed from Qt 6
  core into a separate module.
- **Keep logic in `MainWindow`, test with Qt Test and simulated clicks:**
  slow, brittle, and still needs a display.
