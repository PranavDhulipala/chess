# Track 4 · Threads: the engine client

**You will build** the part of ChessCpp that runs Stockfish: start it as a
child process, talk to it over pipes in the UCI protocol, and serve searches
from several threads safely, with timeouts, cancellation and crash recovery.

**You will learn** processes and pipes on Windows and Linux, threads,
`std::mutex` + `std::condition_variable`, bounded queues and backpressure,
`std::future` / `std::promise`, `std::jthread` / `std::stop_token`, and how to
shut threads down without hangs or leaks.

```text
python tools/make_exercise.py --track 4 --out ../track4
```

## Background

- **UCI** is a text protocol. You send `uci`, `isready`, `position fen …`,
  `go movetime 500`; the engine answers `uciok`, `readyok`, many `info …`
  lines, then `bestmove e2e4`. Try it by hand: run Stockfish in a terminal and
  type the commands.
- **Pipes**: the child's stdin and stdout are connected to us. Each side keeps
  only *its* ends; if a stray copy of the write end stays open, the reader
  never sees end-of-file. That one rule explains most pipe bugs.
- **Why a queue between threads**: the engine runs one search at a time, but
  the app asks from several places (the opponent, the coach, the ranking). A
  queue serialises the requests; one worker thread owns the conversation.
- **Why a second (reader) thread**: a blocking `read` can't time out. The
  reader blocks on the pipe; the worker waits on a queue *with a timeout*, so
  a hung engine can be detected and killed.

## Steps

Do them in order. After each step, build and run `ctest -L track4`
(or `engine_tests` directly) and watch more tests pass.

1. **`BlockingQueue`** (`src/util/blocking_queue.hpp`): `push`, `pop`,
   `pop_for`. Always wait *with a predicate* (spurious wakeups are real), and
   notify after unlocking. Tests: all `queue:` tests.
2. **`parse_info`** (`src/engine/uci.cpp`): walk the words of an `info` line.
   Watch out for `info string …` (free text) and lines without a score.
   Tests: `uci:`.
3. **`ChildProcess::spawn`** (`src/platform/process.cpp`), for your OS (do
   both if you can; CI builds the other one):
   - Windows: `CreatePipe` ×2, mark *our* ends non-inheritable, restrict
     inheritance with `PROC_THREAD_ATTRIBUTE_HANDLE_LIST`, `CreateProcessW`,
     close the child's ends in the parent.
   - Linux: `pipe2(O_CLOEXEC)` ×2, `posix_spawn_file_actions_adddup2`,
     `posix_spawnp`, close the child's ends, ignore `SIGPIPE` once.
4. **`UciEngine::launch`**: spawn, start the reader thread, do the handshake.
5. **`UciEngine::run_search`**: options, `isready`, `position`, `go`, collect
   `info` lines (keep the latest per `multipv`), stop at `bestmove`; enforce a
   deadline (send `stop` once, then give up).
6. **`UciEngine::worker_loop`**: pop until the queue closes; restart the
   engine when a search failed with an `engine:` error; never let a callback
   exception escape the thread.
7. **`~UciEngine`**: the shutdown order matters. Write down why each step
   comes before the next.

Set `CHESSCPP_STOCKFISH` to a Stockfish executable so the Stockfish tests run
(the CMake preset `local` does it for you).

## Definition of done

- `engine_tests` passes, including the `stockfish:` tests.
- `engine_tests` is clean under ThreadSanitizer on Linux
  (`-fsanitize=thread`; track 3 adds a preset).
- The app plays a full game; closing it mid-search exits immediately.

## Labs

1. **Lost wakeup.** In `push`, replace `wait(lock, predicate)` with a plain
   `wait(lock)`. Make the "many producers and consumers" test hang or fail.
   Explain why the predicate fixes it.
2. **Leaked pipe end.** On Windows, remove the `SetHandleInformation` calls
   (or on Linux, the `O_CLOEXEC`). Start two engines and kill one: why does
   the other side never see end-of-file?
3. **Deadlock.** Call the search callback while holding `session_mutex_`, and
   let the callback call `stop()`. Reproduce the hang; get all thread stacks
   (Visual Studio: *Debug → Windows → Parallel Stacks*; Linux: GDB
   `thread apply all bt`) and explain the cycle.

Write a short note on each in `docs/labs/track04.md`.

## Interview questions this track answers

- How do you shut down a worker thread cleanly? What can go wrong?
- Why does a condition variable need a predicate?
- What is backpressure, and what happens without it?
- How do you stop one hung dependency from hanging your whole program?
