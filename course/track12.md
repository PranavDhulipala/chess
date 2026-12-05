# Track 12 · Persistence and API design

**You will build** ChessCpp's storage layer (`src/storage/`, library
`chess_storage`): a game database that stores every game as its moves and
indexes every position it reached, an analysis cache keyed by position and
depth, a transactional outbox so saved games are never lost on their way to
other services, and a `chess_db` command-line tool. The same repository
interface runs on SQLite (the app) and PostgreSQL (the server).

**You will learn** RAII around a C API, `std::expected` error handling,
prepared statements and typed binding with `if constexpr`, transactions and
scope guards, versioned schema migrations, indexes and query plans, WAL,
isolation levels, the N+1 problem, LRU caches and their thread safety,
connection pools, the outbox pattern with at-least-once delivery and
idempotent consumers, versioned file formats, and how to design a public API
that can evolve (semver, deprecation, stable error codes).

```text
python tools/make_exercise.py --track 12 --out ../track12
```

Part 1 (this half) is persistence. Part 2, [below](#part-2--api-design-and-production-operations),
is API design and production operations: protocol evolution, metrics, logs,
traces, health, graceful shutdown, configuration, SLOs, load testing,
deployment and incident drills. The same command generates the starter for both.

## The pieces

| File | Role |
|---|---|
| `src/storage/error.hpp` | `ErrorCode`, `DbError`, `Result<T>` |
| `src/storage/sqlite.*` | `Database`, `Statement`, `Transaction`: RAII over the SQLite C API |
| `src/storage/migrations.*` | numbered migrations, `schema_migrations`, `migrate()` |
| `src/storage/repository.*` | the `GameRepository` interface and the records |
| `src/storage/sqlite_repository.*` | the SQLite implementation |
| `src/storage/pg_repository.*` | the PostgreSQL implementation (libpqxx) |
| `src/storage/lru_cache.hpp` | `LruCache`, `ConcurrentLruCache` |
| `src/storage/analysis_cache.hpp` | read-through / write-through cache over the analysis table |
| `src/storage/connection_pool.hpp` | `ConnectionPool<T>` with RAII leases |
| `src/storage/outbox.*` | `OutboxDispatcher`, `IdempotentConsumer` |
| `src/storage/json_io.*` | versioned JSON import/export |
| `src/storage/version.hpp.in` | CMake turns it into `chesscpp/version.hpp` (semver + git hash) |
| `apps/chess_db.cpp` | the CLI |
| `docs/api-design.md` | the API rules this track follows |

## Background

- **SQLite** is a library, not a server: the database is one file, opened by
  your process. Every call returns a result code; resources (`sqlite3*`,
  `sqlite3_stmt*`) must be released exactly once. That is what RAII and
  move-only types are for.
- **Prepared statements**: SQL is compiled once (`sqlite3_prepare_v2`), then
  run many times with different parameters bound to `?`. Faster, and values
  never become SQL text, so SQL injection is impossible. Never build SQL by
  concatenating user input.
- **Transactions** make several changes atomic. In SQLite, a statement
  outside a transaction is its own transaction, and every commit waits for
  the disk: batching is the biggest performance lever (lab 2).
- **Migrations**: the schema is code. Each change is a numbered, append-only
  script; the database records which ones it has. Upgrading = applying the
  missing ones, in order, each atomically.
- **Positions as keys**: the first four FEN fields (placement, side to move,
  castling, en passant) identify a position; the move counters don't. Using
  that as the key makes transpositions (same position, different move order)
  find each other.
- **The outbox**: you cannot atomically write to a database *and* send a
  message. So write the message into the database, in the same transaction,
  and send it later. Sending can repeat (at-least-once), so receivers dedupe
  (idempotent consumer). Read the comment at the top of `outbox.hpp`.
- **LRU**: keep the N most recently used entries. A hash map finds an entry,
  a linked list keeps the order; `list::splice` moves a node in O(1)
  without invalidating iterators.

## Steps

Do them in order. After each step, build and run `ctest --preset local -L track12`
(or `storage_tests` directly) and watch more tests pass.

1. **Typed binding** (`Statement::bind` in `sqlite.hpp`): one template, an
   `if constexpr` chain on the parameter type. `bind_all(args...)` (given)
   uses it with a fold expression. Tests: `SqliteWrapper.*`.
2. **`Statement::step`** (`sqlite.cpp`): `SQLITE_ROW`, `SQLITE_DONE`, or an
   error; reset after an error so the statement stays usable.
3. **`Transaction::commit`**: the guard must be "disarmed" whatever happens,
   and a failed `COMMIT` must not leave a transaction open. Tests:
   `SqliteTransaction.*`. Read `begin()` and `rollback()`: how do nested
   transactions work?
4. **`migrate`** (`migrations.cpp`). Tests: `Migrations.*`. Ask yourself:
   why does the bookkeeping row go in the *same* transaction as the
   migration? What happens if a newer program has already migrated the file?
5. **`SqliteRepository::add_game`**: game + positions + outbox event in one
   transaction. Use the cached statements (`statement(sql)`) and the
   `ResetOnExit` guard. Tests: `Backends/RepositoryContract.*/sqlite`.
6. **`SqliteRepository::get_analysis`**: one query, the deepest row with
   `depth >= min_depth`. Check with `chess_db explain` that it uses the
   primary key.
7. **`LruCache::get` and `put`** (`lru_cache.hpp`). Tests: `LruCache.*`,
   `ConcurrentLruCache.*`, `AnalysisCache.*`. Why does
   `ConcurrentLruCache::get` need an exclusive lock?
8. **`ConnectionPool::acquire`**: wait with a predicate and a timeout; create
   connections *outside* the lock. Tests: `ConnectionPool.*`.
9. **`OutboxDispatcher::dispatch_once`** and **`IdempotentConsumer::handle`**
   (`outbox.cpp`). Tests: `Outbox.*`. The key test is
   `AtLeastOnceDeliveryPlusAnIdempotentConsumerAppliesOnce`: trace by hand
   which events are delivered when.
10. **`import_games_json`** (`json_io.cpp`): validate the envelope, read the
    games tolerantly. Tests: `JsonIo.*`.
11. **Use it**: `chess_db --db my.db import --white Me e4 e5 Nf3`, `list`,
    `show 1`, `find <FEN>`, `export-json games.json`, `stats`, `dispatch`.
12. **PostgreSQL** (optional, needs a server): read `pg_repository.cpp`, then
    run the contract tests against it:
    `set CHESSCPP_PG_URL=postgresql://user:pw@localhost/chesscpp_test`
    (a throwaway database), `ctest --preset local -L track12`. The same
    tests now run twice, once per backend.

## Definition of done

- `ctest --preset local -L track12` passes (the PostgreSQL tests are skipped
  without `CHESSCPP_PG_URL`; with it, they pass too).
- `chess_db` imports, lists, finds, exports and re-imports games; `chess_db
  version` prints a version with the git hash.
- You can explain, without notes, why the outbox gives exactly-once *effects*
  although delivery is at-least-once.
- The labs below are written up in `docs/labs/track12.md`.

## Labs

1. **Indexes.** Import a few thousand games (`export-json`, duplicate the
   games in the file, `import-json`). Run the position query with
   `chess_db explain`, drop `positions_by_fen` with `chess_db sql`, compare
   plans and timings. What does "COVERING INDEX" mean here, and why is it
   covering?
2. **WAL and commits.** Run
   `storage_tests --gtest_also_run_disabled_tests --gtest_filter=StorageLab.DISABLED_CommitCost`.
   Explain the four rows: what does a commit wait for in each mode, and what
   do you risk with `synchronous=NORMAL`?
3. **Isolation levels.** With PostgreSQL: reproduce a non-repeatable read at
   READ COMMITTED with two sessions, then show REPEATABLE READ prevents it.
   Why does `stats()` use REPEATABLE READ and `add_game` not?
4. **N+1.** Run `StorageLab.DISABLED_NPlusOne`. Why is the difference small
   here and huge against a remote PostgreSQL? How does the schema avoid N+1
   in `list_games`?

Write a short note on each in `docs/labs/track12.md` (the reference write-up
is there; write yours before reading it).

## Interview questions this track answers

- How do you wrap a C resource in C++ so it can't leak or be freed twice?
- Exceptions or `std::expected` for database errors? Where do you convert?
- What is a prepared statement and why does it prevent SQL injection?
- How do you change a production database schema without downtime?
- What does an index cost? How do you know a query uses one?
- What is WAL and what trade-off does `synchronous=NORMAL` make?
- READ COMMITTED vs REPEATABLE READ vs SERIALIZABLE: an anomaly each prevents.
- What is the N+1 problem and why don't tests catch it?
- Design an LRU cache. Make it thread-safe. Make it scale (sharding).
- Why a connection pool? What happens when it is exhausted?
- How do you guarantee an event is published when a row is saved? What is
  an idempotent consumer?
- How do you version a public API and a file format? How do you deprecate?

---

# Part 2 · API design and production operations

**You will build** what turns a server that works on your machine into one
you can run for other people:

- a public API with rules for changing it: a documented surface,
  `[[deprecated]]`, a stable C ABI for plugins with a pimpl host, and a
  symbol-baseline check;
- a wire protocol that evolves without breaking old clients: version 2 adds
  `Move.trace_id` and `MovePlayed.san`;
- observability (`src/ops/`, library `chess_ops`): Prometheus metrics at
  `GET /metrics`, structured JSON logs, and tracing spans whose trace id
  travels from the client through the server into the database calls;
- health and lifecycle: `/api/ready` checks the database and the engine, and
  SIGTERM drains the server gracefully;
- layered configuration (defaults < file < environment < command line) and
  feature flags that change at runtime;
- SLOs (`docs/ops/slo.md`) and a load generator, `chess_load`, to measure
  them;
- a deployment (`deploy/`: Compose, Prometheus, Grafana, a rollback script);
- incident drills behind fault flags, with a postmortem.

**You will learn** API vs. ABI compatibility, the pimpl idiom, symbol
visibility, schema evolution and version negotiation, tolerant readers, the
Prometheus data model (counters, gauges, histograms, labels), why averages
lie and percentiles don't, trace context propagation (W3C `traceparent`),
liveness vs. readiness, graceful shutdown, the decorator pattern, the
twelve-factor configuration order, SLIs/SLOs/error budgets and burn-rate
alerts, load testing and saturation, and how to run a blameless postmortem.

| File | Role |
|---|---|
| `docs/api/` | `chess_core.md` (the public API), `versioning.md`, ADR-0001..0005 |
| `src/daemon/plugin_abi.h`, `plugin_host.*` | plugin ABI 1.1, pimpl host |
| `tools/abi_check.sh`, `tools/abi/chess_core.symbols` | symbol baseline check |
| `src/net/protocol.hpp`, `codec_*.cpp` | `field_since`: per-field versions |
| `src/ops/log.*` | JSON/text logger, trace context |
| `src/ops/metrics*.cpp` | metrics registry: built in, or prometheus-cpp |
| `src/ops/trace*.cpp` | spans: built in, or OpenTelemetry |
| `src/ops/config.*`, `flags.*` | layered configuration, feature flags + watcher |
| `src/ops/health.*` | `HealthMonitor`: readiness from background checks |
| `src/ops/stats.hpp` | percentiles, error budget, burn rate |
| `src/ops/instrumented_repository.*` | a `GameRepository` decorator: metrics, spans, DB faults |
| `src/ops/engine_monitor.*` | keeps the engine alive, with backoff and crash-loop detection |
| `src/net/server.*` | `/metrics`, `/api/ready`, `drain()`, negotiation |
| `apps/chess_server.cpp`, `apps/chess_load.cpp` | the server on `Config`; the load generator |
| `deploy/` | Compose stack, Prometheus rules and alerts, Grafana, `rollback.sh` |
| `docs/ops/` | `slo.md`, `flags.md`, `drills.md`, `runbook-rollback.md`, `postmortems/` |

## Background (part 2)

- **API vs. ABI.** The API is what compiles; the ABI is what links and runs.
  Adding a defaulted parameter keeps the API (callers compile unchanged) but
  breaks the ABI (the mangled name changes, so an old binary can't find the
  symbol). A C struct of function pointers that only grows at the end, with
  a size field, is the most stable ABI there is.
- **Schema evolution.** Our binary codec has no field tags: a decoder reads
  fields by position. So a new field cannot simply appear, and the protocol
  is versioned as a whole. Each field records the version it appeared in
  (`field_since`). A payload of version *v* contains exactly the fields of
  version *v*. Peers agree on min(client, server) in the handshake, and the
  handshake itself is always encoded as v1. JSON is a tolerant reader: it
  ignores fields it does not know. Protobuf gets the same effect from field
  numbers (`proto/chess.proto`). ADR-0005 has the reasoning.
- **Metrics.**
  - A *counter* only goes up; you graph its `rate()`.
  - A *gauge* goes up and down.
  - A *histogram* counts observations into cumulative buckets
    (`le` = "less or equal"), so any quantile can be estimated later,
    summed across servers.
  - Labels make series. A label with unbounded values (a user name, a game
    id) creates unbounded memory: never do that.
- **Percentiles.** The mean hides the slow tail. p99 is the value 99% of
  samples beat. With 40 moves per game, a 1% slow move hits a third of the
  games.
- **Traces.** A trace is a tree of spans sharing one trace id. Each span
  records its parent's id. Within a thread, the current span lives in a
  thread-local context. Never keep that context across a `co_await`, because
  the coroutine may resume on another thread. Across the network, the id
  travels in the message (`Move.trace_id`) or in a `traceparent` header.
- **Liveness vs. readiness.**
  - Live: the process answers. If not, restart it.
  - Ready: it can do useful work right now. If not, stop sending it traffic.
  - A database outage should make the server unready, not get it killed.
  - Checks run in the background, so a probe never waits on a slow
    database, and stale results count as failures.
- **Graceful shutdown.** On SIGTERM, in order:
  1. Report unready, and keep accepting for a moment so the balancer
     notices.
  2. Stop accepting.
  3. Let in-flight work finish until a deadline.
  4. Abort the rest, but store it.
  5. Flush the outbox.
  6. Send what is queued.
  7. Exit 0.
- **SLOs.** An SLI is a ratio of good events. An SLO is a target for it
  over a window. 1 − SLO is the error budget. Burn-rate alerts page when the
  budget is being spent much faster than the window allows. A short window
  and a long window together avoid both flapping and slow detection.

## Steps (part 2)

Run `ctest --preset local -L track12` after each step. On Linux use
`--preset linux-gcc`; the plugin ABI tests run on Linux only. The ops tests
are in `ops_tests` and `net_ops_tests`.

### API design

Read `docs/api/chess_core.md`, `docs/api/versioning.md` and the ADRs in
`docs/api/` first.

1. **A deprecation done right** (`src/core/pgn.cpp`, `to_game`).
   `game_from_pgn` replaces `to_game`. The old function stays as a
   `[[deprecated]]` thin wrapper: make it delegate. Tests: `CoreApi.*`.
   - Why is `to_game` still defined in the `.cpp` and marked
     `CHESS_CORE_API`, instead of becoming an `inline` function in the
     header?
   - Why does the test silence the warning around one line, and not for
     the whole file?
2. **Read the public API** (`docs/api/chess_core.md`). Add a throwaway
   header `src/core/scratch.hpp` and reconfigure. Which test fails, and why
   is that useful? Delete the header again.
3. **Header self-sufficiency.** Remove `#include <optional>` from
   `core/notation.hpp` and build. Which target fails? Why does a header that
   "works" in every `.cpp` still fail here? Put the include back.
4. **Plugin ABI 1.1** (`src/daemon/plugin_host.cpp`, `read_extensions`).
   Read the three 1.1 fields, each only if `CHESS_PLUGIN_HAS_FIELD` says the
   plugin's struct contains it. Tests: `PluginAbi.*`. Then read
   `tests/plugins/abi_plugins.c` and explain how the guard page turns
   "reads one byte too far" from silent garbage into a crash.
5. **`Plugin::explain`.** Call the optional function, or return `""`. Then
   read `plugin_host.hpp`:
   - Why can `Plugin` gain fields without recompiling the files that
     include it?
   - Why are its destructor and move operations defined in the `.cpp`?
6. **The symbol baseline** (Linux):
   `cmake --preset linux-gcc-shared && cmake --build --preset linux-gcc-shared && ctest --preset linux-gcc-shared -R api.`.
   Read `tools/abi/chess_core.symbols`. Why are `Position::put` and
   `generate_pseudo_legal` in it, even though they are private?

### Protocol evolution

7. **Writing and reading by version** (`codec_binary.cpp`, `encode_fields`
   and `decode_alternative`). Write field `F` only if
   `since_version<T>(F) <= version`, and read it under the same condition.
   A v1 payload then has exactly the track 8 bytes. Tests:
   `ProtocolEvolution.Binary*`. `codec_json.cpp` does the same for JSON;
   read it.
8. **Negotiation, server side** (`server.cpp`, the Hello in `dispatch`).
   - Accept any offer >= `MinProtocolVersion`, answer with
     `min(offer, max)`, and speak that version on the connection from then
     on.
   - With `negotiate_down = false` the server behaves like the strict v1
     server; the tests use that to play an old server.
9. **Fallback, client side** (`client.cpp`, `connect_once`). If the server
   answers `UnsupportedVersion`, reconnect and offer one version less.
   Tests: `ProtocolEvolution.*` covers all four old/new combinations.
   - Why must the handshake itself always be encoded as v1?
   - What would go wrong if the server answered a v2 Hello from an old
     server's point of view?

### Observability

10. **JSON escaping** (`log.cpp`, `append_json_escaped`). Tests:
    `OpsLog.*`. Why must control characters become `\u00XX`? What happens
    to a log pipeline when one line is not valid JSON?
11. **The histogram** (`metrics.cpp`, `BuiltinHistogram::observe` and
    `render`). Store per-bucket counts, and make them cumulative when you
    render. Tests: `OpsMetrics.*`. The same tests run against
    prometheus-cpp where it is installed (Windows/vcpkg), so your output
    must match a real client library.
12. **Ending a span** (`trace.cpp`, `Span::end`). Tests: `OpsTrace.*`,
    `NetOps.TheClientsTraceIdReachesSpansAndLogs`.
    - Trace a move: the client's `trace_id` becomes the `move` span, the
      `db.add_game` span is its child, and every log line written meanwhile
      carries the id.
    - Why is the span not kept open across the `co_await` in `dispatch`?

### Health, lifecycle, configuration

13. **Readiness** (`health.cpp`, `HealthMonitor::ready`). Tests:
    `OpsHealth.*`. Why do stale results count as failures? What would a
    readiness check that queries the database *inside* the HTTP handler do
    to a server whose database hangs?
14. **Graceful drain** (`server.cpp`, `ChessServer::drain`). Tests:
    `NetOps.Drain*`. Then run `chess_server`, start a game with two
    `chess_client play` windows, press Ctrl-C, and read the log.
15. **Layered configuration** (`config.cpp`, `Config::load`). Tests:
    `OpsConfig.*`. Report *every* error at once, with its source. Run
    `chess_server --port 80x --log-format xml` and
    `CHESSCPP_PORT=1 chess_server --port 2 --help`.
16. **The flags watcher** (`flags.cpp`, `FlagsWatcher::poll`). Tests:
    `OpsFlags.*`. Why compare file content instead of the modification
    time? Why keep the old flags when the file doesn't parse?

### SLOs and load

17. **Percentiles** (`stats.hpp`, `percentile`). Tests: `OpsStats.*`.
18. **Load test.** Read `apps/chess_load.cpp`. Then run the saturation lab
    below.

### Deployment and drills

19. **Read `deploy/`**: `compose.yaml`, `prometheus/alerts.yml`,
    `rollback.sh`, `README.md`. If you have Docker, run the rollback demo in
    the README. If not, run `deploy/rollback.sh --dry-run deploy 0.3.1`.
20. **Run the slow-DB drill** (`docs/ops/drills.md`, drill 1) without
    Docker, and write a postmortem in `docs/ops/postmortems/`.

## Definition of done (part 2)

- `ctest --preset local -L track12` passes on Windows, and
  `ctest --preset linux-gcc -L track12` passes on Linux, with no warnings.
- `curl localhost:7878/metrics` shows your counters, gauges and
  histograms.
- `/api/ready` turns 503 when you set `fault.db_error_pct` to 100, and back
  to 200 when you set it to 0.
- Ctrl-C on a server with a game in progress gives a clean drain: every
  game is either finished or stored as aborted, and the outbox is empty.
- `docs/labs/track12-ops.md` has your own load-test numbers: games per core,
  latency percentiles, and the saturation point.
- One postmortem in `docs/ops/postmortems/`.
- You can explain the difference between liveness and readiness, between a
  counter and a gauge, and between API and ABI compatibility.

## Labs (part 2)

1. **Break the ABI on purpose and catch it** (Linux, two shared builds of
   `chess_core`).
   1. Build the shared preset and keep a copy:
      `cp build/linux-gcc-shared/libchess_core.so.0.2 /tmp/old.so`.
   2. Make three changes, one at a time, rebuilding after each. After each
      one, run
      `tools/abi_check.sh --filter '^((vtable|typeinfo|typeinfo name|VTT) for |[a-z_]+ )?chess::' /tmp/old.so build/linux-gcc-shared/libchess_core.so; echo $?`:
      - a) add a function, `CHESS_CORE_API int core_answer();`;
      - b) add a defaulted parameter, `perft(const Position&, int depth, bool divide = false)`;
      - c) add a private member, `int spare_ = 0;`, to `Position`.

      Which ones does the tool flag? Which compile fine for every caller
      (API) but would crash an old binary (ABI)? Why does the tool miss (c),
      and what would catch it?
   3. Run `ctest -R api.chess_core_symbols` after (a). Why does an addition
      fail there?
   4. Compare two git revisions, as shown in `docs/api/versioning.md` §6.
      Write it up in `docs/labs/track12.md`.
2. **Saturation** (Linux, `docs/labs/track12-ops.md`). Pin the server to
   one core (`taskset -c 0 chess_server --threads 1 --pbkdf2-iterations 1000 --rate-per-second 1000000 --log-level warn`)
   and run `chess_load --games N --duration 20` with N = 1, 2, 4, … up to
   256, on the other cores.
   - Plot moves/s and p99 against N. Where does throughput stop growing?
   - What happens to latency after that point (Little's law)?
   - How many concurrent games per core would you plan for, at the 50 ms
     p99 SLO?
3. **The slow-DB drill** (`docs/ops/drills.md`). Run it under load. Watch
   `chess_db_latency_seconds` and `chess_move_latency_seconds` in
   `/metrics`, and the `db slow` log lines. Why do moves in games that are
   *not* being stored slow down too? Write the postmortem.
4. **Cardinality.** Add a `user` label to `chess_moves_total`, run
   `chess_load --games 64`, and count the series in `/metrics`. What would
   this do to Prometheus with a million users? Revert it.

## Interview questions (part 2)

- API vs. ABI compatibility: give a change that keeps one and breaks the
  other, in each direction.
- How do you deprecate a function in a C++ library without breaking anyone?
  Why keep the deprecated symbol exported until the next major release?
- Why do plugin systems use a C ABI (a struct of function pointers) instead
  of C++ abstract classes across a `dlopen` boundary? How do you add a
  function to such an ABI without breaking old plugins?
- What is the pimpl idiom? What does it cost, when would you *not* use it
  (hint: `Position`), and why must the destructor be defined where `Impl` is
  complete?
- What does `-fvisibility=hidden` change, and how do you make sure a shared
  library exports only what you meant to?
- Your protocol needs a field that old clients would misread. How do you
  roll it out while old and new clients and servers coexist?
- Counter, gauge, histogram, summary: when do you use each? Why can you add
  histograms across servers, but not summaries' quantiles?
- Why is p99 more useful than the mean? How do you compute it from a
  histogram, and how wrong can that be?
- What is the difference between liveness and readiness? What goes wrong if
  a database outage fails the liveness probe?
- Walk through a graceful shutdown of a stateful server. What is lost if
  you skip each step?
- How does a trace id get from a client, through a server, into a database
  span? What breaks it in coroutine code?
- Define an SLO for a service you know. What is the error budget? When do
  you page?
- How do you find the saturation point of a server? What happens to latency
  past it, and why?
- What makes a postmortem blameless, and why does it matter?
