# Track 5 lab notes: async and coroutines

Reference write-up for the track 5 labs. Your own notes replace this file in
your starter copy.

## 1. Threads, futures, callbacks, coroutines

The same job, "ask the engine for a move, with a timeout, and let the caller
cancel", in four styles.

| | Threads + blocking calls | Futures (`std::future`) | Callbacks | Coroutines (`co_await`) |
|---|---|---|---|---|
| What waits | A whole OS thread (stack of ~1 MB, scheduler entry) | A thread calling `get()` | Nothing: a function pointer is stored | A heap frame (a few hundred bytes) |
| Code shape | Straight-line | Straight-line, but `get()` blocks | Inverted: logic split across handlers | Straight-line, suspends instead of blocking |
| Timeouts | Not possible on a blocking `read`; needs a helper thread (track 4's reader) | `wait_for`, but the work keeps running | Race a timer against the operation | `co_await (op || timer)` |
| Cancellation | Flags checked in loops; kill the process to unblock a `read` | None built in | Ad hoc, per API | `stop_token` / cancellation slots reach the operation being awaited |
| Composition | Joins, latches | `std::future` has no `then` / `when_all` in the standard | Nested callbacks; error paths duplicated | `when_all`, `when_any`, ordinary loops and `try`/`catch` |
| Errors | Exceptions on the thread; must be marshalled across | Exception stored in the future | `error_code` argument in every handler | Exceptions or `expected` flow through `co_await` like normal calls |
| Lifetime pitfalls | Data races, deadlocks | Destructor of an `std::async` future blocks | Captured `this` outlives the object | Reference parameters and lambda captures outlive their referents (labs 2 and 3) |
| Best for | CPU-bound work, simple blocking tools, few connections | Handing one result to one waiting thread | Lowest overhead, library internals | Many concurrent I/O operations with timeouts and cancellation |

**In ChessCpp:**

- `UciEngine` (track 4) uses three threads per engine: callers, a worker and
  a reader. The reader exists only because a blocking `read` cannot time out.
  It needs a mutex for the session and a bounded queue between reader and
  worker.
- `AsioUciEngine` (track 5) uses one io thread. The worker coroutine reads the
  pipe directly, racing each read against a deadline timer. All engine state
  is touched only on the strand, so there is no lock except around the inbox
  that other threads write to.
- `IEngine::search` returns a future for callers that want to block, and
  `search_async` takes a callback. Both engines implement only the callback
  version, and the future is built on it. The interface does not depend on how
  the engine works inside.

**Rule of thumb:** use threads for CPU work (perft, your own search in
track 9) and coroutines on an event loop for waiting (pipes, sockets, timers).
Futures are a bridge between them, and callbacks are what coroutines compile
down to.

## 2. Structured concurrency

The rules `when_all` / `when_any` follow, and why each one matters:

1. **Every child finishes before its parent continues.** `JoinAll` resumes
   the parent only after its counter reaches zero, even if a child failed and
   the others had to be cancelled first. Because of this, `run_child` can take
   references into the parent's frame (the results vector, the error slot).
   With fire-and-forget tasks those references would dangle.
2. **Cancellation flows down.** The group's `stop_source` is linked to the
   parent's token by a `stop_callback`. Each child's `Task` gets the group
   token, and `await_transform` passes it on to everything the child awaits:
   grandchildren and timers.
3. **Errors flow up.** `when_all` keeps the first exception, cancels the
   siblings, waits for them, then rethrows. Nothing is lost or reported twice.
4. **In Asio, the same ideas apply:** `co_spawn` with `bind_cancellation_slot` is
   the parent link, `operator||` cancels the loser and waits for it, and
   `~AsioUciEngine` waits for the worker coroutine before it destroys anything
   the worker uses.

Breaking rule 1 is the most common async bug: a "detached" task that still
uses an object after it is destroyed. `AsioUciEngine` has exactly one
detached coroutine, the writer, and it keeps its `Session` alive with a
`shared_ptr`. That is the price of detaching it.

## 3. Lab: a dangling reference in a coroutine parameter

```cpp
Task<std::size_t> length(ThreadPool& pool, const std::string& s) {
    co_await pool.schedule();
    co_return s.size();            // reads a destroyed std::string
}

Task<std::size_t> t = length(pool, "a temporary");  // std::string temporary
sync_wait(std::move(t));                             // ...died here, at the ';' above
```

The coroutine frame stores the *reference* `s`, not the string. The temporary
`std::string` is destroyed at the end of the full-expression that created the
task. Our tasks are lazy, so the body has not even started by then. ASan
(MSVC `/fsanitize=address`, GCC/Clang `-fsanitize=address`) reports a
**stack-use-after-scope** (or heap-use-after-free for long strings) in
`length`, and the "freed by" stack points at `~basic_string` in the caller.

The code *looks* synchronous, and that is the trap: in a normal function,
the caller's temporaries outlive the call, but a coroutine's call returns at
the first suspension.

Fixes:

- **Take parameters by value** in coroutines unless the caller is known to
  outlive the frame. `AsioUciEngine::Impl::run_search(SearchRequest request)`
  is by value for this reason. The `Pending` it came from happens to live
  long enough today, but a later refactor could change that.
- Or await in the same full-expression: `co_await length(pool, "x")` is
  safe, because the temporary lives until the end of the `co_await`
  expression, which includes the whole suspension.
- References are fine when structured concurrency guarantees the lifetime:
  `detail::run_child` and `run_sync_wait` take references on purpose, and
  the comment says why.

## 4. Lab: lambda capture lifetime

```cpp
auto t = [n = 42, &pool]() -> Task<int> {
    co_await pool.schedule();
    co_return n;                   // reads this->n: the lambda object is gone
}();
sync_wait(std::move(t));
```

A coroutine lambda is a member function. Its frame stores `this`, a pointer
to the closure object, and captures are members of that object. Here the
closure is a temporary that dies at the `;`, so `n` is read through a
dangling pointer. ASan reports a stack-use-after-scope.

The tests do it safely: `auto sleeper = [&](...) -> Task<int> {...};` keeps
the closure in a named variable that outlives every task it creates.

Fixes:

- Keep the lambda alive (a named variable) for as long as its tasks run.
- Pass the data as **parameters** instead of captures. Parameters are copied
  into the frame: `[](int n, ThreadPool& pool) -> Task<int> {...}(42, pool)`.
- C++23 *deducing this* (`[n](this auto self) -> Task<int>`) copies the
  closure into the frame. Check that your compiler supports it.
- `asio::co_spawn(ex, lambda, token)` (the overload that takes a function
  object) stores the callable for the coroutine's lifetime. Prefer it to
  `co_spawn(ex, lambda(), token)` when the lambda captures anything.

## 5. Lab: the `+ 1` in `JoinAll`

`JoinAll::await_suspend` starts every child, and a child can finish
*synchronously* inside `c.handle.resume()`. If the counter started at *n*,
the last synchronous child would bring it to zero and resume the parent from
inside the parent's own `await_suspend`, while the loop is still running.
The parent would then continue (and maybe destroy the children vector) under
the loop's feet. With *n + 1*, the parent holds one count of its own. Only
after it has started every child does it drop that count, and if it was last
it returns `false` ("don't suspend"), so the parent continues on its own
stack.

`ThreadPool::SleepState` solves the same problem with a `phase` flag. A
timer or a stop callback can complete the sleep while `await_suspend` is
still arming the other one, so only a completer that sees `phase == 1`
("fully suspended") may resume the coroutine.

## 6. Lab: threads vs async, measured

Fill in from your machine:
`asio_engine_tests --gtest_filter=AsioStockfish.ManyCallersFromManyThreads`
against the same loop with `UciEngine`.

| | `UciEngine` | `AsioUciEngine` |
|---|---|---|
| Threads per engine (besides callers) | 2 (worker, reader) | 1 (io thread) |
| Locks on the hot path | session mutex, two queue mutexes | inbox mutex only |
| Timeout of a hung read | worker times out on the queue; reader stays blocked until the process is killed | the read itself is cancelled |
| Shutdown of a hung engine | kill the process to unblock the reader, then join | cancellation signal into the worker, then `io.stop()` |
| 100 searches × 20 ms from 4 threads | *measure* | *measure* |

The latency is dominated by Stockfish (`movetime`), so both should be
close. The real difference is in the shutdown paths. Track 4's destructor
needs a careful order of steps that each unblock a thread. Track 5's is "ask,
then cancel", because nothing in it ever blocks.
