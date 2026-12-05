# Track 7 labs: event loop, thread affinity, queued connections, deadlocks

Reference notes for the labs in [course/track07.md](../../course/track07.md).
Each lab breaks one rule on purpose, then explains what you see.

## Background in one page

- **The event loop.** `QApplication::exec()` runs a loop on the main thread:
  take the next event (mouse, paint, timer, *posted call*), deliver it, repeat.
  Everything a widget does happens inside one iteration of that loop. While a
  slot runs, nothing else on that thread runs: no repaint, no input, no timer.
- **Thread affinity.** Every `QObject` belongs to the thread that created it
  (`obj->thread()`; change it with `moveToThread`). Its timers fire there, its
  queued slots run there, and for widgets it must be the main thread. Calling a
  widget from another thread is undefined behaviour; sometimes it works,
  sometimes it corrupts the paint state, sometimes Qt prints a warning.
- **Connection types.** `Qt::DirectConnection` calls the slot right now, on the
  emitting thread. `Qt::QueuedConnection` copies the arguments into an event
  and posts it to the receiver's thread; the slot runs later, in that thread's
  loop. `Qt::AutoConnection` (the default) picks direct if sender and receiver
  live on the same thread *at emit time*, queued otherwise.
  `Qt::BlockingQueuedConnection` posts and then *waits* for the slot to finish.
- **The app's rule.** Engine threads never touch widgets or controllers. They
  call `Executor::post(task)`; `QtExecutor` turns that into
  `QMetaObject::invokeMethod(window, task, Qt::QueuedConnection)`. The task
  checks a generation number before using the result.

## Lab 1: run the callback on the engine thread

**Do:** in `src/ui/qt_executor.hpp` replace the body of `post()` with
`task();` (the starter's STUB does exactly this). Build, play a few moves.

**Observe:**

- `ui_tests` fails `QtExecutor.TasksPostedFromAnotherThreadRunOnTheOwnerThread`:
  the task ran on the posting thread.
- In the app, `on_engine_result` now runs on the engine worker thread. When
  the engine took longer than the 450 ms minimum it applies the move at once,
  so `MainWindow::position_changed` repaints the board, starts the move
  animation and updates the move list *from the worker thread*. What you see
  varies from run to run, which is the point: sometimes nothing; sometimes
  warnings such as `QObject::startTimer: Timers cannot be started from another
  thread` (the animation's timer) or `QObject: Cannot create children for a
  parent that is in a different thread`; sometimes a crash in the paint code
  or the model/view code. A debug build of Qt asserts in
  `QCoreApplication::sendEvent` ("Cannot send events to objects owned by a
  different thread").
- The controller itself is now touched by two threads at once (the UI thread
  calls `play()`, the engine thread `apply_engine_move()`): a data race that a
  ThreadSanitizer build on Linux reports immediately.

**Why:** a callback runs on whatever thread calls it. Nothing in C++ moves a
function call to another thread; only a queue drained by that thread can.

## Lab 2: who owns this object? (thread affinity)

**Do:** add, at the top of the task posted in
`GameController::request_engine_move`'s callback (inside `on_engine_result`),
a log line printing `std::this_thread::get_id()`, and the same in the board's
`moveChosen` handler. Then print it in the engine callback itself, *before*
`post()`.

**Observe:** the callback prints the worker's id; the posted task and the board
handler print the main thread's id. With `ManualExecutor` in the tests,
everything prints the test thread's id, and nothing happens until `drain()`:
the tests decide when "the event loop" runs.

**Then:** delete the window's context object from the post
(`QMetaObject::invokeMethod(qApp, ...)`) and close the window while Stockfish
is thinking at level 11. The queued call can now outlive the window and run
against a destroyed controller if the event loop turns once more (whether it
does depends on timing: a use-after-free that hides). With the window as context, Qt removes posted events for
an object when it is destroyed (`QtExecutor.TaskForADeadContextIsDropped`).

## Lab 3: what a deadlock looks like

**Do:** change `QtExecutor::post` to use `Qt::BlockingQueuedConnection`
("wait until the UI has applied the move, it's safer"). Start a game, let
Stockfish think at level 11 (1.5 s per move), and close the window while it is
thinking.

**Observe:** the window disappears but the process never exits; the CPU is
idle. Attach the debugger (Visual Studio: *Debug → Attach to process*, then
*Debug → Windows → Parallel Stacks*; Linux: `gdb -p <pid>`, `thread apply all bt`):

```text
main thread                          engine worker thread
-----------                          --------------------
MainWindow::~MainWindow              UciEngine::worker_loop
  engines_.player.reset()              search callback
  UciEngine::~UciEngine                  QtExecutor::post
    std::jthread::join   <── waits ──    QMetaObject::invokeMethod(Blocking...)
                                           waits for the main thread's event loop ──┐
                                                                                    │
         └───────────── the main thread is in join(), not in the event loop ◄───────┘
```

Each thread waits for the other: a cycle of waits with no timeout is a
deadlock. Variation: in a slot on the main thread, call a function that does a
`BlockingQueuedConnection` to an object *on the main thread*; Qt detects this
case and prints `Qt: Dead lock detected while activating a
BlockingQueuedConnection`, but it can't see cycles through `join()`,
mutexes or condition variables.

**Fixes, in order of preference:** never block the UI thread on a worker and a
worker on the UI thread at the same time (post, don't wait); stop the workers
*before* the objects they call into are destroyed (`~MainWindow` resets the
engines first, and `UciEngine` cancels queued searches, whose callbacks only
post); if you must wait, wait with a timeout and treat expiry as a bug report.

## Lab 4: a slow slot freezes everything

**Do:** in `MainWindow::position_changed`, add
`std::this_thread::sleep_for(2s)`.

**Observe:** after each move the board doesn't repaint, the clocks stop
updating, and the window greys out ("Not responding" on Windows after ~5 s),
but the engine keeps searching: its threads are fine; it's the one thread that
paints that is busy. Then the clock jumps: `ChessClock` computes time from
`steady_clock`, not by counting timer ticks, so a frozen UI shows stale numbers
but never loses time ([ADR 0004](../adr/0004-injected-clock-source.md)).

**Rule:** a slot must return quickly. Long work goes to another thread (the
engines) or is split into chunks scheduled with `QTimer::singleShot(0, ...)`.

## Questions to answer in your write-up

1. Why does the engine-move task check *both* the generation and the state?
   (Hint: pause bumps the generation; what else could change the state?)
2. `AutoConnection` decides direct vs queued at *emit* time. Give a case where
   the same `connect` is direct once and queued another time.
3. Why must `~MainWindow` reset the engines before `game_`? What would break
   if the members were simply destroyed in reverse declaration order?
4. Why is a `QTimer` not a clock?
