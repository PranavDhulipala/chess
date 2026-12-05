# Track 7 · Architecture: the Qt 6 app

**You will build** the architecture behind the desktop app: a Qt-free
`GameController` with an explicit state machine, chess clocks, undo/redo, a
`LessonController`, the thread boundary between Stockfish and the UI, and a
Qt model for the move list. The window becomes a thin layer that *shows* the
controllers.

**You will learn** layering and dependency inversion (ports and adapters),
state machines, the command and observer patterns, Qt's event loop, thread
affinity and queued connections, model/view, testing UI logic without a UI,
and writing Architecture Decision Records.

```text
python tools/make_exercise.py --track 7 --out ../track7
```

## Background

- **Layers.** `ui → app → engine → core`. `src/app/` has no Qt include: it
  talks to engines through `IEngine`, to time through `ClockSource`, to the
  UI thread through `Executor`, to storage through `SettingsStore`. The UI
  provides Qt implementations (`QtExecutor`, `QtSettingsStore`); tests provide
  fakes (`ManualEngine`, `ManualExecutor`, `ManualClock`, a map store). That
  is dependency inversion: the inner layer owns the interfaces.
- **State machine.** `GameController` is always in exactly one state:
  `Idle` (no game, or paused), `PlayerToMove`, `EngineThinking`,
  `CoachAnalysing` (the player asked for a hint or offered a draw and the
  coach hasn't answered yet), `GameOver`. `can_transition(from, to)` is the
  whole table; see the diagram in [docs/architecture.md](../docs/architecture.md).
- **Threads.** Engine callbacks arrive on engine threads. They do one thing:
  `executor_.post(task)`. The task runs later on the UI thread and checks a
  *generation number*, so a result for a game that was abandoned meanwhile
  (new game, undo, pause) is dropped. Widgets and controllers are touched by
  the UI thread only.
- **Observer.** Commands go down (`play`, `undo`, `hint`...);
  notifications come up through `GameListener` / `LessonListener`. Listeners
  read the controller; they never issue commands from inside a notification.
- **Command pattern.** Every move is a `MoveCommand` (execute/undo, including
  the clock); `CommandHistory` keeps the done and undone stacks.
- **Clocks.** `ChessClock` never ticks. It stores the time left when the
  active side's clock started and computes `remaining()` from `now()` on
  demand. The UI timer only reads it.

## The pieces

| File | Role |
|---|---|
| `src/app/game_controller.*` | The game: state machine, engine requests, coach, hints, draw offers, resign, clocks, undo/redo |
| `src/app/commands.*` | `GameRecord`, `MoveCommand`, `CommandHistory` |
| `src/app/clock.*` | `ClockSource`, `SteadyClock`, `ManualClock`, `ChessClock`, `format_clock` |
| `src/app/lesson_controller.*` | Lessons: the line to find, the opponent's replies, mate-in-one, hints |
| `src/app/executor.hpp` | The thread boundary (`post`, `post_after`) |
| `src/app/settings.*`, `ranking.*`, `coach.*`, `levels.hpp` | Preferences, "rank all moves", grading, levels |
| `src/ui/main_window.*` | Binds widgets to the controllers; presentation state only |
| `src/ui/qt_executor.hpp` | `Executor` as a queued `invokeMethod` |
| `src/ui/move_list_model.*`, `move_list_view.hpp` | The move list as a `QAbstractListModel`, shown in two columns |
| `src/ui/board_widget.*` | Board: themes, last-move and check highlights, drag/click, move animation |
| `docs/adr/` | Why it is built this way |

## Steps

Do them in order. After each step, build and run `ctest --preset local -L track7`
and watch more tests pass.

1. **Clocks** (`src/app/clock.cpp`): `ChessClock::remaining` and `press`.
   Store time "as of `since_`" and compute; never count ticks. Tests: `Clock.*`.
2. **Commands** (`src/app/commands.cpp`): `MoveCommand::execute` (snapshot the
   clock, play, add the note, press the clock), then `CommandHistory::execute`
   and `undo` (redo is given). Tests: `Commands.*`.
3. **The transition table** (`can_transition` in `game_controller.cpp`). Draw
   it on paper first. Tests: `GameStateMachine.*`.
4. **Playing a move** (`GameController::play`) and **asking the engine**
   (`request_engine_move`): the callback runs on an engine thread, so it only
   posts. Then **handling the answer** (`on_engine_result`) on the owner
   thread: drop stale results, handle errors, respect the minimum delay.
   Tests: `Controller.AfterMyMoveTheEngineIsAsked`, `...EngineCallbackOnlyPosts`,
   `...StaleEngineMoveIsIgnored`, `...EngineErrorPausesTheGame`.
5. **Take back** (`GameController::undo`): invalidate pending results, undo
   to the player's turn. Tests: `Controller.TakeBack*`, `Controller.Undo*`.
6. **Flag fall** (`check_flag`): who wins, and when it's a draw instead.
   Tests: `Controller.Flag*`, `Controller.Moving*`.
7. **Lessons** (`lesson_controller.cpp`): `find_mate_in_one`, then
   `LessonController::play`. Tests: `Lessons.*`, `MateInOne.*`.
8. **The Qt side**: `QtExecutor::post` (queued, never direct) and
   `MoveListModel::setNotes` (insert/remove/dataChanged, never a reset).
   Tests: `ui_tests` (`QtExecutor.*`, `MoveListModel.*`; the model is checked
   by `QAbstractItemModelTester`).
9. **Write an ADR** for a decision you would make differently, or one not yet
   recorded (e.g. "listeners are interfaces, not Qt signals"). Use the format
   in `docs/adr/`.

## Smoke test

The app can drive itself and save a screenshot, which is how it is checked
without clicking:

```text
ChessCpp --screenshot play.png --moves e2e4,g1f3,f1c4 --rank --clock 3
ChessCpp --screenshot lessons.png --tab 1
ChessCpp --screenshot lesson.png --tab 1 --lesson 5 --theme Blue
ChessCpp --screenshot editor.png --moves e2e4 --tab 2 --theme Green
```

`--clock N` picks a time control (index into `time_control_options()`),
`--theme` a board theme. Script runs don't save settings.

## Keyboard

| Key | Action |
|---|---|
| ← → Home End | Step through the game |
| Ctrl+Z / Ctrl+Y | Take back / redo |
| H | Hint |
| P | Pause / resume (clocks stop) |
| F | Flip the board |
| Ctrl+N | New game |

## Definition of done

- `ctest --preset local -L track7` passes: `app_tests` (no Qt) and `ui_tests`.
- `src/app/` contains no Qt include (`grep -r "#include <Q" src/app` is empty).
- `MainWindow` contains no game rules: no "whose turn is it", no generation
  counter, no engine move parsing.
- The app runs on Windows and Ubuntu; a full game with a 3+2 clock works,
  including pause, take back, redo, a draw offer and resigning.
- Closing the window while Stockfish thinks exits at once.

## Labs

Notes in [docs/labs/track07.md](../docs/labs/track07.md).

1. **Wrong thread.** Make `QtExecutor::post` call the task directly. Which
   test catches it? What does the app do?
2. **Thread affinity.** Log thread ids in the engine callback, the posted task
   and a board slot. Then post to `qApp` instead of the window and close the
   window mid-search: why is the window the right context object?
3. **Deadlock.** Use `Qt::BlockingQueuedConnection` in `post` and close the
   window while Stockfish thinks. Get all thread stacks and explain the cycle.
4. **Frozen UI.** Sleep 2 s in a slot. What stops, what keeps running, and why
   don't the clocks lose time?

## Interview questions this track answers

- What is thread affinity in Qt? What happens if you call a widget from a
  worker thread?
- Direct vs queued vs blocking-queued connections: when is each right, and how
  does `AutoConnection` choose?
- How do you test UI logic without a UI?
- How do you ignore the result of an async operation that is no longer wanted?
- Why model a feature as a state machine? How do you make illegal transitions
  impossible?
- Command pattern vs memento for undo: trade-offs?
- Why should a clock compute time rather than count timer ticks?
- What is an ADR and what goes in one?
