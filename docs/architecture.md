# Architecture

## Layers (C4 "container" view of the desktop app)

```text
┌──────────────────────────── ChessCpp.exe ─────────────────────────────┐
│  ui (Qt Widgets)       MainWindow, BoardWidget, EvalBar,              │
│                        MoveListModel/View, QtExecutor, QtSettingsStore│
│        │ commands ▼              ▲ GameListener / LessonListener      │
│  app (no Qt)           GameController, LessonController, ChessClock,  │
│                        CommandHistory, coach, ranking, AppSettings    │
│        │ IEngine ▼               ▲ callbacks (engine threads → post)  │
│  engine                UciEngine (worker + reader threads), FakeEngine│
│        │                                                              │
│  core                  Position, Game, notation, perft                │
└───────────────────────────────────────────────────────────────────────┘
            │ pipes (UCI)
            ▼
      stockfish × 3 (player, coach, analyst)
```

Dependencies point inward only: `ui → app → engine → core`. `app` never
includes a Qt header; it is tested with `ManualEngine`/`FakeEngine`, a
`ManualExecutor` and a `ManualClock` (`tests/game_controller_tests.cpp`).

## Threads

| Thread | Owns | May call |
|---|---|---|
| UI (main) | all widgets, `GameController`, `LessonController`, `MoveListModel` | everything on this thread |
| engine worker (one per `UciEngine`) | the UCI conversation | `Executor::post()` only |
| engine reader (one per `UciEngine`) | the pipe from the engine | the engine's own queue |

The only door from an engine thread to the UI thread is `Executor::post`
(`QtExecutor` = `QMetaObject::invokeMethod(window, task, Qt::QueuedConnection)`).
See [ADR 0002](adr/0002-engine-results-posted-through-executor.md) and the
lab [docs/labs/track07.md](labs/track07.md).

## GameController state machine

```text
                       new_game (player to move)
          ┌────────────────────────────────────────────┐
          │                                            ▼
       ┌──────┐  new_game (engine to move)      ┌──────────────┐  hint() / offer_draw()   ┌────────────────┐
       │ Idle │ ──────────────────┐             │ PlayerToMove │ ───────────────────────► │ CoachAnalysing │
       └──────┘                   │             └──────────────┘ ◄─────────────────────── └────────────────┘
        ▲  ▲ pause() / engine     │      engine moved ▲   │ play()     analysis arrived          │ play()
        │  │ error (any running)  ▼                   │   ▼                                       │
        │  │              ┌────────────────┐ ─────────┘                                           │
        │  └───────────── │ EngineThinking │ ◄────────────────────────────────────────────────────┘
        │                 └────────────────┘
        │                         │ checkmate, stalemate, draw rules,
        │ new_game                │ resign, draw agreed, flag fall (from any running state)
        │                         ▼
        │                   ┌──────────┐
        └────────────────── │ GameOver │ ── undo() ──► PlayerToMove / EngineThinking
                            └──────────┘
```

The authoritative version is `can_transition()` in
`src/app/game_controller.cpp`; `tests/game_controller_tests.cpp` checks the
table and that every transition the controller makes in a scripted game is
in it. `Idle` with a game in progress means *paused* (`paused()`); the clock
is stopped in `Idle` and `GameOver`.

Things that are **not** states on purpose: reviewing an old position (the
window's `view_`; the game goes on underneath), the position editor and the
lessons (separate tabs with their own controller).

## Patterns, and why they are here

| Pattern | Where | Why |
|---|---|---|
| Observer | `GameListener`, `LessonListener`; Qt signals inside `ui` | the controllers don't know the window exists |
| Command | `MoveCommand`, `CommandHistory` | undo/redo, clocks restored ([ADR 0003](adr/0003-command-pattern-for-undo.md)) |
| Strategy / ports & adapters | `IEngine`, `Executor`, `ClockSource`, `SettingsStore` | swap Stockfish/fake, Qt/queue, real/manual time, QSettings/map |
| Model–view | `MoveListModel` + `MoveListView` | incremental row updates, the view keeps its scroll position |
| State machine | `GameState` + `can_transition` | one table instead of interacting booleans |

## Decisions

See [adr/](adr/README.md).
