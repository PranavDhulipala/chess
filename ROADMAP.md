# Roadmap

ChessCpp is a complete modern C++ systems-software curriculum built around one
real project: a desktop chess app with a coach, an engine client, an
online-play server, an analysis service, a game database and its own engine
with SIMD and GPU evaluation.

**How it works:** for each track you get the interfaces and tests that define
"done"; **you write the implementation**, then get it reviewed. The rules core
(track 0) is the tested baseline everything else is built on and checked against.

**Features vs labs:** most topics are real features of the chess system. Topics
that don't fit a feature (ABA, mutation testing, ELF internals …) are
standalone **labs** in `labs/`, inside the same repository, using the same
build, tests and CI. Each lab ends with a write-up in `docs/labs/`.

**Out of scope:** ROS 2/DDS, MQTT, robot↔cloud sync. Those belong to a
separate robotics project, where they fit for real. Everything learned here
carries over to it.

## System overview

```text
┌──────────────────────── desktop ────────────────────────┐
│  Qt 6 app (ui)                                          │
│     │ signals/slots                                     │
│  app: GameController, Coach, Lessons                    │
│     │                │                │                 │
│  core (rules)   engine: IEngine   storage: SQLite       │
│                   ├── UciEngine ──────┼── pipes/UCI ──► Stockfish (sandboxed)
│                   └── own engine / plugins (dlopen)     │
└─────┬───────────────────┬───────────────────────────────┘
      │ TCP+TLS / WebSocket   │ gRPC (HTTP/2)        UDP: LAN discovery
      ▼                       ▼
 chess_server            chess_analyzerd
 (accounts, games,       (Linux daemon, systemd,
  PostgreSQL, REST)       metrics, traces, health)
```

## Tracks

Each track lists what you build, the topics it covers, and its definition of
done. Do them roughly in order; each one leans on the ones before it.

### 0. Rules core ✅ (baseline)
Move generation, FEN, SAN, draw rules, perft verified against published counts,
CI on Windows and Ubuntu.
*Topics:* C++23 basics, `std::expected`, CMake presets, testing, CI.

### 1. Modern C++ language and standard library
Refactor the core using the language properly.
- **Compile time:** `constexpr` / `consteval` attack tables built by the compiler; `static_assert` that they are right.
- **Templates and concepts:** a `MoveGenerator` concept; `generate<Captures>` / `generate<Quiets>`; `if constexpr`; variadic templates and fold expressions.
- **Static vs dynamic polymorphism:** CRTP vs virtual for evaluators; measure the difference.
- **Type erasure:** a hand-written `AnyEvaluator` (what `std::function` and `std::any` do inside).
- **Vocabulary types:** `std::optional`, `std::variant` + `std::visit` (UCI messages as a variant), `std::any`, `std::tuple` and structured bindings, `std::expected`.
- **Views of data:** `std::string_view` and `std::span`, and their lifetime traps.
- **Ranges and views:** move-filtering pipelines; write a custom view.
- **Text and time:** `std::format` custom formatters (`Move`, `Position`); `std::chrono` for game clocks (durations, `steady_clock` vs `system_clock`).
- **Files:** `std::filesystem` for PGN libraries and the lessons folder.
- **Diagnostics:** `std::source_location` in a tiny logging/assert helper.
- **Hash containers:** `std::unordered_map` with a custom hash for `Position`; load factor and rehashing measured.
- **Error handling:** `std::expected` vs exceptions vs error codes, chosen per layer with reasons; exception safety guarantees; `noexcept`.
- **Value types:** `<=>`, `[[nodiscard]]`, strong types (`Square` as a type, not an `int`).

*Done:* core tests still pass; tables are compile-time; a short note per topic in `docs/notes/`.

### 2. Memory and performance
- Count allocations (replace global `operator new`); reach **zero allocations per perft node** with a fixed-capacity `MoveList`.
- Data layout: `sizeof`/`alignof`, padding, a 16-bit packed `Move`, cache lines, AoS vs SoA.
- Make/unmake versus copy-make: measure and explain.
- RAII, rule of zero/five, move semantics, ownership with `unique_ptr` / `shared_ptr` / `weak_ptr`.
- Allocators: `std::pmr` monotonic arena per search; placement `new`; small-buffer optimization in your own type.
- **Bitboards:** `<bit>` (`popcount`, `countr_zero`), magic bitboards, perft-verified against the mailbox generator.
- **Crash lab:** `Game::position()` returns a reference into a vector that reallocates. Reproduce, catch with AddressSanitizer, fix the API.
- **Leak lab:** a `shared_ptr` cycle found with LeakSanitizer / Valgrind, fixed with `weak_ptr`.
- **Profiling lab:** `perf` (Linux) or the VS profiler; find the hot spot, show before/after.

*Done:* zero allocations, measured speedups, lab write-ups.

### 3. Build, binaries, testing and robustness
Set this up early so every later track uses it.

**Build and binaries**
- Compiler vs linker errors: produce and read each kind (missing definition, ODR violation, duplicate symbol, template instantiation errors).
- Static vs shared libraries: build `chess_core` both ways; symbol visibility (`__declspec(dllexport)`, `-fvisibility=hidden`); export headers.
- ABI: what breaks it (layout, inline functions, `std::` types across a DLL boundary); a lab that breaks it on purpose.
- Build types: Debug, Release, RelWithDebInfo, plus sanitizer builds as presets.
- CMake properly: targets and usage requirements, `install` / `export` / `find_package` config files, toolchain files, precompiled headers.
- Dependencies: vcpkg (manifest mode) as the main path; a short comparison with Conan.
- Cross-compilation: build for Linux ARM64 with a toolchain file (run it under QEMU).

**Testing**
- Unit, integration and end-to-end tests, and what each level is for.
- GoogleTest: fixtures, parameterized tests (the perft table), gMock; dependency injection so code is testable.
- Property-based tests: make/unmake, FEN, SAN and PGN round-trips on random games.
- Golden / snapshot tests: perft-divide output, PGN export.
- Mutation testing (Mull): prove the tests catch real bugs; interpret coverage, not just collect it.
- Benchmarks with Google Benchmark; avoid measuring the optimizer away.
- Fuzzing: FEN, SAN, PGN and UCI parsers with libFuzzer; fix what it finds.

**Git and code review**
- Branching (trunk-based with short-lived branches), small reviewable commits, rebasing vs merging, `git bisect` to find a regression.
- Pull requests: description template, self-review checklist, reviewing someone else's change, CODEOWNERS, protected branches with required checks.

**Static analysis and CI**
- `clang-tidy`, warnings as errors, ASan + UBSan and TSan jobs, coverage report, a fuzz smoke test.

*Done:* CI builds static and shared, runs every test level, sanitizers, fuzzing and benchmarks on every push.

### 4. Concurrency: threads and lock-free
- `IEngine` interface plus `FakeEngine` (design for testability).
- `UciEngine`: child process, a reader thread, a **bounded** thread-safe queue with backpressure, `std::future` / `std::promise`.
- Cancellation with `std::jthread` / `std::stop_token`; request ids so stale results are dropped; timeouts.
- Safe shutdown: `quit`, timed wait, then kill. Crash recovery (restart and resubmit).
- A thread pool; parallel perft; measure scaling across cores.
- Condition-variable pitfalls: spurious and lost wakeups, predicate loops, notify under lock or not.
- Lock ordering, `std::scoped_lock`, starvation, priority inversion (with a written explanation).
- Atomics and the memory model: relaxed / acquire / release / seq_cst, with litmus tests; `std::latch`, `std::barrier`, `std::counting_semaphore`.
- **Lock-free lab:** an SPSC ring buffer, then an MPMC queue; lock-free vs wait-free; the **ABA problem** reproduced; safe memory reclamation with hazard pointers or epoch-based reclamation.
- **Deterministic concurrency tests:** an injectable clock and scheduler so tests replay the same interleaving; stress tests under TSan.
- **Labs:** false sharing, a data race caught by TSan, a deadlock diagnosed with GDB `thread apply all bt`.

*Done:* `chess_play` plays Stockfish in the terminal; tests pass with `FakeEngine`; TSan clean; lock-free queue passes stress tests.

### 5. Async and coroutines
- C++20 coroutines from scratch: your own `generator<T>` (yield legal moves) and `task<T>`; promise types, awaiters, symmetric transfer, frame lifetime.
- Event loops with Asio (standalone): timers, `async_read_until`, strands.
- Rewrite the engine client on Asio with `co_await`; compare with track 4.
- **Structured concurrency:** no fire-and-forget tasks; cancellation propagates parent→child (Asio cancellation slots); `when_all` / `when_any`.
- Backpressure in async pipelines: bounded channels, slow consumers.
- **Lab:** a dangling reference captured in a coroutine, caught with ASan.

*Done:* engine client v2 passes the same tests as v1; a write-up comparing threads vs async.

### 6. Linux internals
- Processes: `pipe`, `fork`/`exec` (or `posix_spawn`), `waitpid`, `SIGCHLD`, `SIGPIPE`; watch it with `strace`.
- `epoll` directly once (what Asio does underneath).
- Signals: graceful shutdown on `SIGINT`/`SIGTERM`; async-signal safety.
- **Binaries:** ELF layout with `readelf`, `objdump`, `nm`; symbol resolution; `ldd`, RPATH / RUNPATH and `$ORIGIN`; why "works on my machine" fails.
- **Dynamic loading:** evaluators as plugins loaded with `dlopen` / `dlsym` (and `LoadLibrary` on Windows) behind a stable C ABI.
- **`chess_analyzerd`:** a systemd service: `journalctl`, resource limits, restart policies, file permissions.
- Debugging: GDB on core dumps, backtraces, thread inspection, `rr` record/replay.
- Packaging: CPack `.deb`, a Windows zip/installer, a Docker image for the daemon.

*Done:* `sudo apt install ./chesscpp.deb` works; plugins load at runtime; the daemon survives `kill -9` of its engine.

### 7. Architecture: the Qt 6 app
- Layers: `ui → app → core/engine/storage`; dependency inversion, ports and adapters.
- An explicit state machine in `GameController` (Playing, Reviewing, Editing, Lesson).
- Event-driven design: signals/slots as the event boundary; engine work off the UI thread.
- Plugin architecture: engines and evaluators discovered at runtime (from track 6).
- Features: play, coach grades, ranking all moves (MultiPV), position editor, lessons, PGN save/load, clocks.
- Design patterns where they earn their place: command (undo/redo), observer, strategy, factory.
- `docs/adr/`: Architecture Decision Records. `docs/architecture.md`: C4 diagrams.

*Done:* the app runs on Windows and Ubuntu; `GameController` is unit-tested without widgets.

### 8. Networking
- **TCP:** connection lifecycle (handshake, `TIME_WAIT`, half-close), Nagle and `TCP_NODELAY`, keepalives.
- **`chess_server`** on Asio coroutines: framing and partial reads, a versioned binary protocol, many clients, timeouts, backpressure.
- **Serialization:** Protobuf schemas; compare with JSON and a hand-rolled binary format.
- **UDP:** LAN game discovery with broadcast/multicast; loss and reordering handled.
- **DNS:** resolution with Asio's resolver; what fails and how it looks.
- **TLS:** Asio + OpenSSL; certificates, certificate validation, what a man-in-the-middle looks like.
- **HTTP:** a small REST API (HTTP/1.1) for game history; HTTP/2 understood through gRPC.
- **WebSockets:** live spectating of games.
- **gRPC on `chess_analyzerd`:** unary `BestMove` plus server-streaming `Analyze`; deadlines and cancellation.
- **Resilience:** retries with backoff and jitter, timeouts everywhere, idempotency keys, reconnect with session recovery (resume a game after a dropped connection), rate limiting.
- **Accounts:** authentication (password hashing, tokens) and authorization (who may move in which game).
- **Network lab:** a service unreachable from another machine; diagnose with `ss`, `ip`, `tcpdump`/Wireshark and firewall rules.

*Done:* two Qt apps play each other through `chess_server` over TLS, survive a dropped connection, and a browser can spectate.

### 9. Your own engine (algorithms and high-performance design)
- Alpha-beta, iterative deepening, move ordering (MVV-LVA, killers, history), quiescence search, pruning.
- Zobrist hashing plus a transposition table (collisions, replacement policy).
- **Lazy SMP:** multithreaded search sharing a lock-free transposition table.
- Engine architecture: time management, UCI protocol, clean separation of search, evaluation and move generation.
- Measure strength with SPRT matches against earlier versions.

*Done:* the engine plays in the Qt app; each improvement is backed by a match result.

### 10. SIMD, GPU and Python
**10A. SIMD and CPU performance**
- An NNUE-style evaluator: scalar C++ first, then AVX2 intrinsics; auto-vectorization reports; LTO and PGO.

**10B. CUDA and GPU programming** (optional: needs an NVIDIA GPU)
- CUDA is optional: the evaluator always has a CPU path (scalar and SIMD), CMake builds the GPU backend only when the CUDA toolkit is found, and the tests run the same positions through every backend that is present. Without a GPU, do the batching and memory-layout parts on the CPU.
- A batched evaluation kernel versus the CPU: memory hierarchy, coalescing, host↔device transfer, streams; profile with Nsight Systems and Nsight Compute.

**10C. Python/C++ interoperability**
- pybind11 bindings for the core: ownership and lifetimes across the boundary, exception translation, releasing the GIL for long searches, the buffer protocol and NumPy arrays (positions as tensors).
- Train the evaluation network in Python; load the weights back in C++.
- Package wheels (scikit-build-core) for Windows and Linux.
- **Lab:** a lifetime bug where Python keeps a pointer into a dead C++ object.

*Done:* the engine uses the trained network; CPU vs SIMD vs GPU curves; `pip install` works.

**10D. Self-play retraining** (extension; the GPU helps but is not required)
- Today's network imitates PeSTO from random positions and loses about 540 Elo to it (`docs/labs/track09.md`, section 6). Fix the data, not the network:
- **Data generation in C++:** many concurrent self-play games of our engine (fixed nodes per move, random opening plies, adjudication), each position labelled with its search score *and* the game result; a compact binary format; filters (no positions in check, no captures pending); deduplication. Throughput is the lab: positions per second per core.
- **Training in PyTorch** (on the GPU when present, CPU otherwise): the same 768→256→32→1 shape, loss on a blend of score (sigmoid-scaled) and result, quantization-aware export to the existing `.nnue` format; the C++ loader and AVX2/CUDA inference stay unchanged.
- **The loop:** generate → train → SPRT against the current default (`chess_match --sprt`) → promote only on H1. Each generation is versioned with its data, seed and Elo.
- **Lab:** Elo per generation; how much data a gain costs; what the search depth of the labels buys.

*Done:* a retrained network wins the SPRT against PeSTO and becomes the default again; the loop is one script; every promoted network has its match result recorded.

### 11. Security and release engineering
**Security**
- Threat model the system (STRIDE): server, daemon, plugins, engine process, file formats.
- Input validation at every boundary; serialization vulnerabilities (oversized lengths, deep nesting) found by fuzzing the protocol.
- Secure memory handling: bounds, integer overflow, wiping secrets; hardening flags (stack protector, `_FORTIFY_SOURCE`, PIE, Control Flow Guard).
- TLS configuration and certificate validation done right; secrets management (no secrets in the repo; environment / secret files).
- Sandboxing: run the engine with dropped Linux capabilities, seccomp and namespaces.
- Supply chain: pinned dependencies, vulnerability scanning, Dependabot.

**Release engineering**
- Semantic versioning, a changelog, reproducible builds (verify two builds are byte-identical).
- A CI release pipeline: Windows and Linux artifacts, Docker images, an apt repository.
- **Containers:** multi-stage Dockerfiles for `chess_server` and `chess_analyzerd` (small runtime images, non-root user, health checks), image scanning, and a Compose file for local runs.
- SBOM generation (CycloneDX); signed releases (Sigstore / cosign).
- Crash reporting (minidumps with crashpad) and opt-in telemetry.

*Done:* a tagged commit produces signed, reproducible artifacts with an SBOM; the threat model is written down.

### 12. Persistence, API design and production operations
**Persistence**
- SQLite game database in the app: schema, transactions, indexes (measured with `EXPLAIN QUERY PLAN`), migrations.
- PostgreSQL for `chess_server`: connection pooling, transaction isolation levels.
- Schema evolution in the database *and* the protocol (adding fields without breaking old clients).
- Caching: an LRU analysis cache; invalidation.
- A durable queue (outbox pattern) so finished games are never lost.

**API design**
- Designing the public C++ API of `chess_core`: interface stability, versioning, deprecation, backward compatibility.
- Pimpl and stable ABIs for the plugin interface.

**Production operations**
- Structured logs, metrics and traces (OpenTelemetry) across the services.
- Health and readiness checks; graceful shutdown and draining.
- Configuration management and feature flags.
- SLOs and error budgets for `chess_server`; load and capacity testing (how many games per core).
- Deployment and rollback with Docker Compose.
- **Incident drills:** inject a failure (slow DB, engine crash loop), debug it from dashboards and logs, write a postmortem.

*Done:* the server meets its SLO under load; a rollback works; one postmortem is written.

### 13. Game modes, variants and practice
- **Variant rules in the core:** Chess960 (castling with the king and rook on any file), King of the Hill, Three-check, Atomic, Crazyhouse (drops and pockets). Standard chess must stay exactly as fast: variant checks stay out of the hot path, and perft speed is measured before and after.
- **Engines per variant:** Stockfish for standard and Chess960 (`UCI_Chess960`), our own engine (track 9) for the rest; the app asks which engine supports a variant.
- **Practice with goals:** a scenario is a position, a side, an opponent and a goal checked after every move: stop the promotion, trap a piece, hold the draw, convert the win, survive N moves, opening traps.
- **Handicap play:** remove any pieces, or pick odds presets (queen, rook, knight, pawn and move).
- **Modes:** play as White, Black or Random; bullet, blitz, rapid, classical and correspondence time controls; puzzles and a timed puzzle run; analysis board; online play.

*Done:* every variant passes published perft numbers; standard perft speed is unchanged; every scenario is checked with Stockfish; all modes can be started from the app.

### 14. Deep reinforcement learning: an AlphaZero-style engine (needs an NVIDIA GPU to train)
- **The network:** a residual CNN over the board as 8×8 planes (pieces, repetition, castling, side to move) with a policy head (moves as 73×8×8) and a value head; written in PyTorch, exported to ONNX.
- **Inference in C++:** ONNX Runtime (CUDA execution provider, CPU fallback) or LibTorch behind one `PolicyValueNet` interface; batched evaluation with a queue that gathers leaf positions from many search threads.
- **MCTS:** PUCT selection, Dirichlet noise at the root, virtual loss for parallel search, tree reuse between moves, temperature for move choice in early plies.
- **Self-play and training loop:** workers play games against themselves, a replay buffer feeds training, new networks are gated by an SPRT match against the previous best (as in 10D). Checkpoints, metrics and resumable runs.
- **As an engine:** `IEngine` and UCI like track 9, so the app, `chess_match` and the coach can use it; compare against our alpha-beta engine and Stockfish skill levels.
- **Lab:** Elo against training steps; batch size vs GPU utilisation vs nodes per second; MCTS against alpha-beta at equal time; what a small network on one GPU can and cannot learn (scale it honestly: real AlphaZero used thousands of TPUs).

*Done:* a training run on one GPU produces a network that beats a random mover by a wide margin and measurably improves across generations; the engine plays in the app; the lab records the learning curve.

## Practices throughout

- **Code review:** every track lands as a pull request with a self-review checklist, then a review.
- **Refactoring legacy code:** a deliberately messy `labs/legacy` module, put under characterization tests, then refactored safely.
- **Documentation:** README, ADRs, architecture docs and API docs kept current.
- **Open source:** contribute at least one fix upstream to a dependency used here.
- **Interview write-ups:** for each track: the problem, the architecture, the hardest trade-off, failure modes, debugging approach, measured results, what you'd change.

## Coverage map

| Area | Track |
|---|---|
| Language: templates, concepts, `constexpr`, CRTP, type erasure | 1 |
| Standard library: vocabulary types, ranges, `format`, `chrono`, `filesystem`, hashing | 1 |
| RAII, ownership, allocators, `pmr`, cache behavior | 2 |
| Data structures and algorithms | 2, 9 |
| Compilers, linkers, ABI, static/shared libs, CMake, cross-compilation | 3, 6 |
| Testing: unit to end-to-end, property, golden, mutation, fuzzing | 3 |
| Threads, atomics, memory model, lock-free, ABA, reclamation | 4, 9 |
| Coroutines, Asio, structured concurrency, backpressure | 5, 8 |
| Linux processes, signals, `epoll`, ELF, `dlopen`, systemd, GDB, `rr` | 6 |
| Architecture, state machines, plugins, design patterns, Qt | 7 |
| TCP, UDP, DNS, TLS, HTTP, WebSockets, gRPC, serialization | 8 |
| Retries, idempotency, session recovery, rate limiting, auth | 8 |
| SIMD, CUDA, GPU profiling | 10 |
| Python/C++ interop, NumPy, wheels | 10 |
| Self-play data pipelines, PyTorch training, quantization-aware export | 10D, 14 |
| Deep RL: MCTS, policy/value networks, ONNX Runtime / LibTorch inference, batched GPU serving | 14 |
| Security, supply chain, sandboxing | 11 |
| CI/CD, reproducible builds, SBOM, signing, releases | 11 |
| Databases, migrations, caching, durable queues, schema evolution | 12 |
| API design and versioning | 12 |
| Logging, metrics, tracing, health checks, SLOs, incidents | 12 |
| Code review, refactoring, docs, open source | Throughout |

## Toolchain notes

- MSVC 19.34 (VS 2022 17.4) lacks `std::print`, `std::generator` and `views::enumerate`. Writing your own `generator<T>` in track 5 is part of the learning; updating Visual Studio adds the rest.
- Linux-only parts (`perf`, Valgrind, `rr`, ELF, seccomp, systemd) need Ubuntu: WSL (`wsl --install -d Ubuntu-24.04`) or a Linux machine.
- Track 10B needs an NVIDIA GPU (local or cloud).
- Track 14 needs an NVIDIA GPU to train (an RTX 3070-class card is enough for a small network) plus PyTorch and ONNX Runtime; inference falls back to the CPU.
