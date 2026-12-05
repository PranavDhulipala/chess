# Track 12 labs: persistence

Reference write-up for the labs of [course/track12.md](../../course/track12.md).
Numbers were measured on the reference PC (Windows 11, NVMe SSD, MSVC Release
build, SQLite 3.54); yours will differ, the *ratios* should not.

Tools used:

```text
chess_db --db lab.db sql     "<query>"     # run a query, print rows
chess_db --db lab.db explain "<query>"     # EXPLAIN QUERY PLAN
storage_tests --gtest_also_run_disabled_tests --gtest_filter=StorageLab.*
```

The lab database: 6000 games imported from JSON (three 20-ply openings,
repeated), giving 126 000 rows in `positions` but only 61 distinct positions.

## Lab 1: indexes and `EXPLAIN QUERY PLAN`

The query behind `find_games_with_position`:

```sql
SELECT count(DISTINCT game_id) FROM positions
WHERE fen = 'r1bqkb1r/1ppp1ppp/p1n2n2/4p3/B3P3/5N2/PPPP1PPP/RNBQK2R w KQkq -'
```

| Schema | Plan | `chess_db sql` wall time |
|---|---|---|
| with `positions_by_fen` | `SEARCH positions USING COVERING INDEX positions_by_fen (fen=?)` | 25 ms |
| index dropped | `SCAN positions` | 47 ms |
| (process start + open, `SELECT 1`) | | 23 ms |

So the query itself costs ~2 ms with the index and ~24 ms without: the scan
reads all 126 000 rows; the index search reads only the 2000 matching
entries. The cost of the scan grows with the table, the search with the
answer. **COVERING** means the index alone holds every column the query
needs (`fen`, plus `game_id` and `ply`, which in a `WITHOUT ROWID` table are
the primary key and therefore in every index entry), so SQLite never touches
the table itself.

Other plans worth reading:

| Query | Plan | Why |
|---|---|---|
| `get_analysis` (`WHERE fen = ? AND depth >= ? ORDER BY depth DESC LIMIT 1`) | `SEARCH analysis USING PRIMARY KEY (fen=? AND depth>?)` | the primary key `(fen, depth)` serves both the filter and the order: no sort step |
| `pending_events` (`WHERE dispatched_at IS NULL ORDER BY id`) | `SCAN outbox USING INDEX outbox_pending` | a *partial* index: it contains only undispatched rows, so "scan the index" reads just the backlog, however large the history |

Indexes are not free: each one is updated on every insert (`add_game`
writes ~20 `positions` rows, each touching the table and the index). Index
what you query; check with `EXPLAIN QUERY PLAN` that the index is used; drop
indexes that no plan uses.

## Lab 2: commits, journal modes and WAL

`StorageLab.DISABLED_CommitCost` inserts 2000 rows, first in autocommit mode
(every `INSERT` is its own transaction), then inside one transaction:

| journal_mode | synchronous | commit per row | one transaction |
|---|---|---|---|
| DELETE (rollback journal) | FULL | 6210 ms | 4.0 ms |
| DELETE | NORMAL | 5227 ms | 3.8 ms |
| WAL | FULL | 1090 ms | 1.3 ms |
| WAL | NORMAL | 62 ms | 0.8 ms |

- **The commit is the expensive part, not the insert.** A durable commit
  waits for the disk to confirm (`fsync` / `FlushFileBuffers`): ~3 ms each
  with a rollback journal, which also creates, writes and deletes the journal
  file every time. 2000 rows in one transaction cost one commit.
  `chess_db import-json` therefore wraps the whole import in one outer
  transaction (each `add_game` nests as a SAVEPOINT): faster, and
  all-or-nothing.
- **WAL** (write-ahead log) appends changes to `db-wal` and copies them into
  the main file later (a *checkpoint*). A commit is one sequential append and,
  with `synchronous=NORMAL`, no sync at all: syncing happens at checkpoints.
  The trade-off: after a *power loss* (not an application crash) the last
  few transactions may be lost; the database is never corrupted. That is the
  right trade for a game database; it would not be for a bank.
- **Readers and writers.** In rollback-journal mode a writer locks out readers
  while it commits. In WAL mode readers keep reading the last committed
  snapshot while one writer appends: the `PooledSqliteRepositoriesShareOneFile`
  test relies on it (4 threads, 4 connections, one file). There is still only
  one writer at a time: `BEGIN IMMEDIATE` takes the write lock at the start of
  the transaction, and `busy_timeout` makes the others wait instead of failing
  with `SQLITE_BUSY` immediately. (With a plain `BEGIN DEFERRED`, two
  transactions can both read, then both try to upgrade to write: one gets
  `SQLITE_BUSY` that waiting cannot fix, a deadlock SQLite breaks by failing
  one of them.)

## Lab 3: isolation levels

SQLite is simple: transactions are **serializable** (one writer at a time,
readers see a snapshot). PostgreSQL lets you choose, per transaction:

| Level | Sees | Anomaly still possible |
|---|---|---|
| READ COMMITTED (default) | each *statement* sees data committed before it started | non-repeatable reads, lost updates with read-modify-write in the application |
| REPEATABLE READ | the whole transaction sees one snapshot | write skew |
| SERIALIZABLE | as if transactions ran one after another | none; but commits may fail with `serialization_failure` and must be retried |

How the reference code chooses:

- `add_game` runs at READ COMMITTED: it only inserts, and the atomicity we need
  (game + positions + outbox event together) comes from the transaction, not
  from isolation.
- `stats()` runs at REPEATABLE READ, read-only: it runs six `count(*)`
  queries, and at READ COMMITTED a game committed between two of them would
  make `positions` and `games` disagree. One snapshot makes them consistent.
- Counters such as `attempts = attempts + 1` are written as a single `UPDATE`,
  not read-then-write in C++, so they are safe at any level.

Experiment (with `CHESSCPP_PG_URL` set and two `psql` sessions): in session A
`BEGIN ISOLATION LEVEL READ COMMITTED; SELECT count(*) FROM games;`; in B,
`chess_db --pg <url> import e4`; in A run the count again: it changed. Repeat
with `REPEATABLE READ`: it does not, until A commits. libpqxx maps
`serialization_failure` and `deadlock_detected` (both `transaction_rollback`)
to `ErrorCode::Busy`, the code callers already treat as "retry".

## Lab 4: the N+1 query problem

"List the games, then for each game ask how many positions it has" is
1 + N queries. `StorageLab.DISABLED_NPlusOne`, 2000 games:

| Approach | Queries | Time (SQLite, in process) |
|---|---|---|
| list, then one `count(*)` per game | 2001 | 1.6 ms |
| `SELECT game_id, count(*) FROM positions GROUP BY game_id` | 1 | 1.0 ms |

In-process SQLite hides the problem: a query is a function call, and each
`count(*)` is an index search on the primary key. With PostgreSQL on another
machine, every query is also a network round trip (0.2–1 ms): 2000 round
trips add a whole second, regardless of how fast the database is. That is
why N+1 bites in production and not in tests with SQLite.

The repository is shaped to avoid it: a game row carries its moves (one
`TEXT` column), so `list_games` returns complete games in one query instead
of fetching moves per game. Where per-item data really lives in another
table, fetch it in one query (`JOIN`, `GROUP BY`, or `WHERE game_id IN (...)`
for the page of ids) and assemble in C++.

## What I would change next

- Store moves compactly (16-bit move codes in a `BLOB`) once databases grow:
  `positions` dominates the size; a Zobrist hash (track 9) instead of the FEN
  text would shrink the index by ~5×.
- Import is now CPU-bound, not I/O-bound (5.5 s for 6000 games in one
  transaction, almost all of it replaying moves to compute FENs): profile it
  (track 3) before touching the database code.
- On PostgreSQL, let several dispatchers share the outbox with
  `SELECT ... FOR UPDATE SKIP LOCKED` instead of one poller.
