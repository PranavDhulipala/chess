# ADR 0002: Engine results reach the controllers through an injected `Executor`

- **Status:** accepted (track 7 v2)
- **Context:** `IEngine::search_async` calls its callback on an engine
  thread. The controllers and every widget belong to the UI thread and are not
  thread-safe. v1 solved this inside `MainWindow` with
  `QMetaObject::invokeMethod(this, f, Qt::QueuedConnection)`, which ties the
  game logic to Qt.

## Decision

`src/app/executor.hpp` defines a two-function interface:

```cpp
class Executor {
    virtual void post(Task) = 0;                        // any thread -> owner thread
    virtual void post_after(milliseconds, Task) = 0;
};
```

Engine callbacks do exactly one thing: `executor_.post(...)` with the result
and the *generation number* the request was made under. The posted task runs
on the owner thread and drops the result if the generation changed (new game,
undo, pause) or the state is no longer `EngineThinking`.

- The app uses `QtExecutor` (`src/ui/qt_executor.hpp`): a queued
  `invokeMethod` on the main window. If the window is destroyed first, Qt
  discards the queued call.
- Tests use `ManualExecutor`: a queue the test drains when it chooses.

## Consequences

- One rule to review: *callbacks only post*. The thread boundary is a single
  line per engine call.
- Tests control ordering exactly ("the engine answered, then the user took the
  move back, then the queue ran").
- Delays (the 450 ms "let the human see it" pause, the lesson opponent's
  reply) go through `post_after`, so tests don't sleep.
- Shutdown order matters and is documented in `~MainWindow`: stop the engines
  (joining their threads) before destroying the controllers, so no engine
  thread can call into a dead object.

## Alternatives considered

- **`QFuture` / `QtConcurrent` + `QFutureWatcher`:** idiomatic Qt, but again
  Qt in `app`, and cancellation of queued UCI searches doesn't map onto it.
- **A mutex in the controller:** every method would lock, listeners would be
  called with the lock held (deadlock risk, see the track 4 lab), and widgets
  still must only be touched on the UI thread, so we'd need the queue anyway.
- **`std::future` polled from a `QTimer`:** works, but polling adds latency
  and hides the ownership question rather than answering it.
