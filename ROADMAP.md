# Roadmap

ChessCpp is one complete, real system: a desktop chess app with a coach,
an engine client, a networked analysis service, a ROS 2 integration, cloud
telemetry and GPU evaluation. It is built as a hands-on way to master the
skills of a senior/staff C++ systems engineer.

**How it works:** for each track you get the interfaces and tests that define
"done"; **you write the implementation**, then get it reviewed. The rules core
(track 0) is the tested baseline everything else is built on and checked against.

## System overview

```text
                         ┌──────────────── desktop ────────────────┐
                         │  Qt 6 app (ui)                          │
                         │     │ signals/slots                     │
                         │  app: GameController, Coach, Lessons    │
                         │     │                │                  │
                         │  core (rules)     engine: IEngine ──────┼── pipes/UCI ──► Stockfish
                         └─────┬────────────────┬─────────────────-┘
                               │ gRPC           │ MQTT (offline queue)
                               ▼                ▼
                     chess_analyzerd       broker ──► cloud stats
                     (Linux, systemd,      (games, events, metrics)
                      metrics, traces)
                               ▲
                               │ ROS 2 action / topics (DDS)
                     ros2 chess nodes ("chess robot")
```

## Tracks

Each track lists what you build, the topics it covers, and its definition of done.
They are roughly in order, but tracks 5–9 can be done in any order once 2 is done.

### 0. Rules core ✅ (baseline)
Move generation, FEN, SAN, draw rules, perft verified against published counts,
CI on Windows and Ubuntu.
*Topics:* modern C++23, CMake presets, testing, CI.

### 1. Memory and performance
- Count allocations (replace global `operator new`); reach **zero allocations per perft node** with a fixed-capacity `MoveList`.
- Data layout: `sizeof`/`alignof`, field ordering and padding, a 16-bit packed `Move`, `static_assert`s.
- Make/unmake versus copy-make: measure it and explain when each wins.
- Value semantics, RAII, rule of zero/five, move semantics in `Game`.
- **Crash lab:** `Game::position()` returns a reference into a vector that reallocates. Reproduce the dangling reference, catch it with AddressSanitizer, fix the API.
- **Performance lab:** `perf record` / `perf report` (Linux) or the VS profiler: find the hot spot and show before/after.
- Stretch: bitboards with magic numbers, perft-verified against the mailbox generator.

*Done:* perft tests pass, zero allocations, measured speedup, lab write-ups in `docs/labs/`.

### 2. Concurrency: the engine client
- `IEngine` interface plus `FakeEngine` (design for testability first).
- `UciEngine`: a reader thread, a thread-safe queue (mutex + condition variable), `std::future` / `std::promise` results.
- Cancellation with `std::jthread` / `std::stop_token`; request ids so stale results are dropped.
- Safe shutdown: `quit`, then a timed wait, then kill. No leaked threads, no hangs.
- Engine-crash recovery (restart and resubmit).
- Parallel perft with a task-based thread pool; measure scaling across cores.
- **Race lab:** an unsynchronized field, caught by ThreadSanitizer.
- **Hang lab:** a lock-order inversion, diagnosed with GDB `thread apply all bt`.

*Done:* `chess_play` plays Stockfish in the terminal; the tests pass with `FakeEngine`; TSan is clean.

### 3. Linux systems
- A POSIX process layer: `pipe`, `fork`/`exec` (or `posix_spawn`), `waitpid`, `SIGCHLD`, `SIGPIPE`; watch it with `strace`.
- Signals: graceful shutdown on `SIGINT`/`SIGTERM`.
- **`chess_analyzerd`:** an analysis daemon run as a systemd service with logs in `journalctl`, resource limits, restart policies and file permissions.
- Debugging with GDB: core dumps, backtraces, thread inspection.
- Packaging: CPack `.deb` for Ubuntu, a zip/installer for Windows; a Docker image for the daemon.

*Done:* `sudo apt install ./chesscpp.deb` works; the daemon survives `kill -9` of its engine.

### 4. Software architecture: the Qt 6 app
- Layers: `ui → app → core/engine`; dependencies only point inward (ports and adapters).
- An explicit state machine in `GameController` (Playing, Reviewing, Editing, Lesson).
- Signals/slots as the event boundary; no engine or rules logic in widgets.
- Features: play, coach grades, ranking all moves (MultiPV), position editor, lessons from `lessons.json`, PGN save/load, clocks.
- `docs/adr/`: Architecture Decision Records. `docs/architecture.md`: C4 context, container and component diagrams.

*Done:* the app runs on Windows and Ubuntu; `GameController` is unit-tested without Qt widgets.

### 5. Networking and APIs
- A gRPC API on `chess_analyzerd`: unary (`BestMove`) plus server streaming (`Analyze` streams depth, score and principal variation).
- Deadlines, cancellation, retries with backoff, idempotency keys.
- **Network lab:** the daemon bound to `127.0.0.1` is unreachable from another machine. Diagnose it with `ss`, `ip`, `ping`, `traceroute` and firewall rules (the same diagnosis as "a ROS 2 node is alive but receives nothing").
- TCP versus UDP, ports and sockets, DNS: a written explanation using your own service.

*Done:* the Qt app can analyze on a remote machine through gRPC, with streaming results.

### 6. Messaging and offline-first sync (robot ↔ cloud pattern)
- Publish game events and telemetry over MQTT (QoS 0/1/2, retained messages, last will).
- **Offline-first:** a local durable queue (SQLite), retries, idempotent event ids, ordering per game, duplicate-tolerant consumer, backpressure when the queue is full.
- A comparison note: DDS vs MQTT vs gRPC vs Zenoh (delivery guarantees, ordering, persistence, recovery).
- **Design doc:** client↔cloud sync that survives a network outage, with a diagram, interfaces, failure modes and trade-offs.

*Done:* pull the network mid-game; every event arrives exactly once (effectively) after reconnecting.

### 7. ROS 2 and DDS ("chess robot")
- ROS 2 Jazzy packages: a `board_state` publisher, an `engine` **lifecycle node**, a `find_best_move` **action** (feedback = live analysis), parameters, launch files, callback groups and executors.
- QoS experiments: reliable vs best-effort, `transient_local` durability for the latest board, deadlines, liveliness.
- **Labs:** reproduce and explain one discovery failure (domain IDs, network interfaces) and one QoS mismatch.
- Integration tests with `launch_testing`.

*Done:* a launch file brings up the nodes; the Qt app or the command line drives a game over ROS 2.

### 8. Observability
- Structured logs (JSON), metrics (Prometheus: requests, latency histograms, errors, saturation, engine restarts), traces (OpenTelemetry) through gRPC → daemon → engine.
- A dashboard covering latency, error rate and recovery time.
- **Design doc:** fleet-style observability for many daemons.

*Done:* one slow request can be traced end to end and explained from the dashboard.

### 9. GPU and inference latency (NVIDIA GPU + CUDA toolkit)
- A position evaluator: material and piece-square tables first, then a small neural network.
- A batched CUDA kernel versus the CPU; host↔device transfer, kernel time, synchronization.
- Profile with Nsight Systems; find the batch size where the GPU wins.
- **Write-up:** where latency comes from in a GPU inference pipeline, and how to investigate it.

*Done:* measured CPU vs GPU curves and the latency breakdown in `docs/labs/`.

### 10. Robustness and quality
- Fuzz the FEN, SAN and UCI parsers (libFuzzer) and fix what it finds.
- Sanitizer builds in CI (ASan + UBSan, TSan); `clang-tidy`; warnings as errors.
- Code coverage reports.

*Done:* CI runs sanitizers and fuzzing smoke tests on every push.

### 11. Your own engine (DSA)
- Alpha-beta search, iterative deepening, move ordering, quiescence search.
- Zobrist hashing plus a transposition table (hash maps, collisions, replacement policy).
- Speak UCI so the Qt app (and Stockfish matches) can use it; measure its strength.

## Interview material this produces

Write-ups for each track give you ready answers for "explain a system you built":
the problem, the architecture, your ownership, the hardest trade-off, failure
modes, debugging approach, measurable results, and what you'd change.
