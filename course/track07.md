# Track 7 · Architecture: the Qt 6 app

**Status:** first version done (playable). The refactoring steps below turn
it into the target architecture and are the exercises of this track.

**You will build** the desktop app: a board you can drag pieces on, an
evaluation bar, a coach that grades your moves, a ranking of every legal
move, a position editor and interactive lessons.

**You will learn** Qt Widgets, signals and slots, keeping a UI responsive
while work runs on other threads, layering (UI → app → engine → core), state
machines, and testing UI logic without a UI.

## The pieces

| File | Role |
|---|---|
| `src/ui/board_widget.*` | Draws the board; click or drag to move; emits only legal moves |
| `src/ui/eval_bar.*` | Win-chance bar |
| `src/ui/main_window.*` | The tabs and the game flow |
| `src/ui/lesson_loader.*` | Reads `data/lessons.json` (compiled into the app as a Qt resource) |
| `src/app/coach.*` | Grading rules (no Qt), unit-tested in `tests/app_tests.cpp` |
| `src/app/levels.hpp` | The 11 opponent levels |

**The threading rule:** engine callbacks arrive on engine threads. They never
touch widgets. They `post()` a lambda to the UI thread, which checks a
*generation number*, so results for a game that was abandoned meanwhile
(new game, take back) are ignored.

## Exercises

1. **Extract `GameController`** (`src/app/`, no Qt): move the play logic
   (start, user move, engine move, take back, hint, game over, feedback) out
   of `MainWindow`. It talks to the UI through a small interface (or
   callbacks). Test it with `FakeEngine`: "after the user's move the engine
   is asked for a move", "take back returns to my turn", "stale engine moves
   are ignored".
2. **An explicit state machine**: Playing / EngineThinking / Reviewing /
   GameOver / Editing / Lesson. Draw it in `docs/architecture.md`; make
   illegal transitions impossible.
3. **Command pattern** for undo/redo of moves in analysis mode.
4. **Write an ADR** (`docs/adr/0001-*.md`) for one decision, e.g. "engine
   callbacks are posted to the UI thread instead of using QFuture".

## Smoke test

The app can drive itself and save a screenshot, which is how it is checked
without clicking:

```text
ChessCpp --screenshot shot.png --moves e2e4,g1f3 --rank
ChessCpp --screenshot shot.png --tab 1 --lesson 5
```

## Definition of done

- `GameController` has unit tests that run without Qt widgets.
- The app runs on Windows and Ubuntu.
