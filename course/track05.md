# Track 5 · Async and coroutines

**You will build** two things. First, a small coroutine library from
scratch: `Task<T>`, `Generator<T>`, a thread pool you can `co_await` onto,
cancellable timers, `when_all` and `when_any`. Second, version 2 of the
engine client: `AsioUciEngine`, which talks to Stockfish over *asynchronous*
pipes with standalone Asio and `co_await`, and passes the same tests as the
track 4 `UciEngine`.

**You will learn** how C++20 coroutines really work (promise types,
awaiters, `coroutine_handle`, symmetric transfer, frame lifetime), cooperative
cancellation with `std::stop_token`, structured concurrency, event loops
(`io_context`), strands, timers, `co_spawn` / `use_awaitable`, racing
operations with `||`, Asio cancellation slots, overlapped I/O on Windows and
the reactor on Linux, and the lifetime bugs that coroutines make easy.

```text
python tools/make_exercise.py --track 5 --out ../track5
```

Part 2 needs Asio (`vcpkg install asio`, standalone, no Boost). Without it
CMake skips `chess_asio_engine` and its tests, and part 1 still builds.

## The pieces

| File | Role |
|---|---|
| `src/async/task.hpp` | `Task<T>`, `get_stop_token`, `sync_wait` |
| `src/async/generator.hpp` | `Generator<T>` (MSVC 19.34 has no `std::generator`) |
| `src/async/move_walk.*` | Generators over chess positions: legal moves, a lazy perft |
| `src/async/thread_pool.*` | `ThreadPool` with `schedule()` and `sleep_for()` awaitables |
| `src/async/when_all.hpp` | `when_all`, `when_any` |
| `src/async/async_process.*` | A child process with Asio streams for stdin/stdout |
| `src/async/asio_uci_engine.*` | `AsioUciEngine`, an `IEngine` on Asio |
| `tests/async_tests.cpp` | Part 1 tests |
| `tests/asio_engine_tests.cpp` | Part 2 tests (Asio basics, then the track 4 engine tests) |
| `tests/hung_engine.cpp` | A fake UCI engine that hangs on `go`: timeouts without Stockfish |

## Background

- **A coroutine is a function that can suspend.** Its locals live in a heap
  *frame*, not on the stack. The compiler rewrites the body around a
  *promise* object (your `promise_type`) and calls its hooks:
  `initial_suspend`, `final_suspend`, `return_value`, `unhandled_exception`,
  `yield_value`, `await_transform`. A `coroutine_handle` is a pointer to the
  frame: `resume()`, `done()`, `destroy()`.
- **`co_await x`** asks the *awaiter* three things: `await_ready()` (can I skip
  suspending?), `await_suspend(h)` (I'm suspended now, here is my handle: who
  resumes me?), `await_resume()` (the result, or throw). `await_suspend` may
  return `void` (stay suspended), `bool` (`false` = resume me right away) or
  a handle (resume *that* one instead: symmetric transfer).
- **Symmetric transfer.** If task A awaits task B which finishes at once, a
  naive `B.resume()` inside A, then `A.resume()` inside B's end, nests stack
  frames: a loop of a million awaits overflows the stack. Returning the next
  handle from `await_suspend` lets the compiler do a tail call instead.
- **Lazy tasks.** Our `Task` starts only when awaited, so it always has a
  continuation by the time it finishes. Eager tasks (like `std::async`) need a
  synchronisation step to decide "who is first", and are easy to leak.
- **Cancellation is cooperative.** Nothing can stop a coroutine from the
  outside; a `std::stop_token` is a request it checks, and a
  `std::stop_callback` is how a *waiting* operation (a timer) notices at once.
- **Structured concurrency.** Concurrent work has a parent that waits for
  it, like a block waits for its statements. No fire-and-forget: every child
  ends before its parent returns, errors flow up, cancellation flows down.
  That is what makes it safe for children to borrow from the parent.
- **Event loop.** `asio::io_context::run()` is a loop: wait for the operating
  system to say some I/O finished (IOCP on Windows, epoll on Linux), then run
  the handler. A **strand** guarantees handlers posted to it never run at the
  same time, even with several threads in `run()`: a mutex without blocking.
- **Async pipes.** Windows anonymous pipes cannot do overlapped I/O, so they
  cannot be waited on by IOCP. Named pipes opened with
  `FILE_FLAG_OVERLAPPED` can. On Linux any pipe works with epoll.

Read `docs/labs/track05.md` for the comparison of threads, futures,
callbacks and coroutines; this track is where you earn an opinion on it.

## Steps

Do them in order. After each step build and run `ctest -L track5 --timeout 30`
(or `async_tests` / `asio_engine_tests` directly). A half-written awaiter
usually *hangs* rather than fails (nobody resumes the coroutine), hence the
timeout.

**Part 1: coroutines from scratch** (`async_tests`)

1. **`Task<T>`** (`src/async/task.hpp`):
   - `Task::Awaiter::await_suspend`: store the awaiting coroutine as the
     continuation, then *return the task's handle* to start it.
   - `FinalAwaiter::await_suspend`: return the continuation (or
     `std::noop_coroutine()` when there is none).
   - `await_transform`: if the awaited thing has `set_stop_token`, give it
     ours. One `if constexpr (requires ...)` line.
   Tests: `Task.*`. `SymmetricTransferDoesNotGrowTheStack` crashes if you
   call `resume()` instead of returning a handle (try it).
2. **`Generator<T>`** (`src/async/generator.hpp`): `advance()` resumes the
   body to the next `co_yield` and rethrows what it threw. Then
   **`move_sequences`** (`src/async/move_walk.cpp`): a recursive generator of
   all move sequences of a given depth. Its count is perft (20, 400, 8902).
   Tests: `Generator.*`.
3. **`ThreadPool`** (`src/async/thread_pool.*`):
   - `schedule()`: the thread hop, one line.
   - `SleepAwaiter::await_suspend` and `SleepState::complete`: the hard one.
     A sleep can end two ways (timer or stop token) on two different
     threads, and either may happen *while `await_suspend` is still
     running*. Exactly one of them may resume the coroutine, and nobody may
     touch the awaiter after another thread could have resumed it. Draw the
     interleavings before you write code; `ManySleepsRacingWithCancellation…`
     runs a thousand of them.
   Tests: `ThreadPool.*`.
4. **`when_all` / `when_any`** (`src/async/when_all.hpp`): fill in the
   `on_done` callbacks. The joining machinery (`JoinAll`, a counter that
   starts at *n + 1*) is given: read it and work out why the `+ 1`.
   Tests: `WhenAll.*`, `WhenAny.*`.

**Part 2: the engine client on Asio** (`asio_engine_tests`)

5. **Async pipes** (`src/async/async_process.cpp`), for your OS:
   - Windows `make_pipe`: `CreateNamedPipeW` with a unique name,
     `FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE`, not inheritable;
     then `CreateFileW` the client end, inheritable and *synchronous*.
   - POSIX `spawn`: as in track 4, then `assign` our ends to
     `stream_descriptor`s.
6. **`send`**: a write queue. Only one `async_write` may be in flight on a
   stream; queue lines and let a single writer coroutine drain them.
7. **`read_line`**: `co_await (async_read_until(...) || timer.async_wait(...))`.
   The loser is cancelled through its cancellation slot. Use
   `as_tuple(use_awaitable)` so EOF is a value, not an exception.
8. **`worker`**: the loop UciEngine's worker thread ran, as one coroutine:
   take a request (or wait on the `wake` timer, Asio's condition variable),
   run it, restart a broken engine, always call the callback once.

Then read `~AsioUciEngine`: polite (`stop`, `quit`), then a cancellation
signal into the worker after a grace period, then `io.stop()`. Compare with
`~UciEngine`.

Set `CHESSCPP_STOCKFISH` (the `local` preset does it) so the `AsioStockfish`
tests run; the `AsioEngine` tests use `hung_engine` and run everywhere.

## Definition of done

- `ctest -L track5` passes, including the `AsioStockfish` tests.
- `asio_engine_tests` and `engine_tests` pass the *same* behaviour tests:
  v2 is a drop-in replacement for v1.
- `async_tests` is clean under AddressSanitizer (MSVC: `/fsanitize=address`;
  GCC: `-fsanitize=address`) and ThreadSanitizer on Linux.
- `docs/labs/track05.md` holds your comparison and the lab notes.

## Labs

1. **Dangling reference in a coroutine parameter.** Write
   `Task<std::size_t> length(const std::string& s)` that hops to the pool and
   returns `s.size()`; call it as `length("a temporary")` and await it later.
   Build with ASan and read the report: which object died, and when? Fix it
   two ways (by-value parameter; awaiting in the same full-expression) and
   explain why `run_search(SearchRequest request)` takes its argument by value.
2. **Lambda capture lifetime.** `auto t = [n]() -> Task<int> { co_await
   pool.schedule(); co_return n; }();` The lambda object is a temporary; the
   frame keeps a pointer to it. Reproduce with ASan, then fix it.
3. **The `+ 1` in `JoinAll`.** Start the counter at *n* instead of *n + 1*
   and make `when_all` of tasks that finish synchronously fail. Explain the
   interleaving.
4. **Threads vs async.** Measure both engine clients: threads used, memory,
   and latency of 100 short searches from 4 caller threads. Which code was
   easier to make correct on shutdown, and why?

Write a short note on each in `docs/labs/track05.md`.

## Interview questions this track answers

- What does the compiler generate for a coroutine? Where do its locals live?
- What is symmetric transfer and what bug does it prevent?
- Why are lazy tasks easier to get right than eager ones?
- How do you cancel an operation that is waiting on a timer or on I/O?
- What is structured concurrency? What goes wrong with fire-and-forget?
- Threads, futures, callbacks, coroutines: when would you pick each?
- What is a strand, and why can it replace a mutex?
- Why can't a blocking `read` time out, and how do async I/O and an event
  loop fix that?
- How can a coroutine end up with a dangling reference even though the code
  "looks synchronous"?
