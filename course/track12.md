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

The production-operations half of roadmap track 12 (logs, metrics, traces,
SLOs, deployment, incident drills) is a separate track and not part of this one.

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
