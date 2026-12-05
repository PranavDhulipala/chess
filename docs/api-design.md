# API design: stability, errors, versioning, deprecation

How ChessCpp's public C++ interfaces are designed so that they can evolve
without breaking the code that uses them. The storage layer (`src/storage/`,
track 12) is the worked example; the same rules apply to `chess_core` and,
later, the engine plugin interface.

Track 12 part 2 applies them to the other two stable interfaces, in
[`docs/api/`](api/):

- [The public API of `chess_core`](api/chess_core.md): what is stable, what
  is internal, and the tests that enforce it (header self-sufficiency, a
  committed list of exported symbols).
- [Versioning, compatibility and deprecation](api/versioning.md): semver for
  `chess_core`, the plugin ABI (now 1.1) and the protocol; API vs ABI; the
  deprecation process; checking ABI compatibility with `tools/abi_check.sh`.
- Decision records: [ADR-0001](api/ADR-0001-c-abi-for-plugins.md) to
  [ADR-0005](api/ADR-0005-protocol-evolution-by-negotiated-version.md).

## 1. What is public

A library has a small **public surface** and a larger private inside. Only the
surface is promised to stay compatible.

| Public (stable) | Private (may change any time) |
|---|---|
| `storage/error.hpp`: `ErrorCode`, `DbError`, `Result<T>` | the text of error messages |
| `storage/repository.hpp`: `GameRepository`, the record structs, `position_key` | `SqliteRepository`'s statement cache, SQL text |
| `storage/sqlite.hpp`: `Database`, `Statement`, `Transaction` | how errors are classified internally |
| `storage/lru_cache.hpp`, `connection_pool.hpp`, `outbox.hpp`, `json_io.hpp` | `PostgresRepository` (only reachable through the factory) |
| the database schema *as seen through migrations* | table layout details not read by other programs |
| the `chesscpp.games` JSON format, version 1 | pretty-printing of the JSON |
| `chess_db` commands and exit codes (0 ok, 1 error, 2 usage) | `chess_db` output formatting |

Rules that keep the surface small:

- **Depend on interfaces.** Callers use `GameRepository&`, never
  `SqliteRepository` directly (except to create one). The PostgreSQL class is
  not even in a header: `open_postgres_repository()` returns the interface.
  This is the "factory + interface" form of the *pimpl* idea: the
  implementation can change completely without recompiling callers.
- **Keep third-party types out of public headers.** `sqlite.hpp` forward-declares
  `sqlite3` instead of including `<sqlite3.h>`; nothing public mentions
  `pqxx::` or `nlohmann::`. Users of `chess_storage` do not inherit our
  dependencies, and we can swap them.
- **Value types for data.** `GameRecord`, `AnalysisRecord` and `OutboxEvent` are
  plain structs with defaulted comparison: easy to construct in tests, easy to
  serialise, no hidden behaviour.

## 2. Errors

Storage operations fail for ordinary reasons (disk full, row exists, server
down), so they return `Result<T> = std::expected<T, DbError>` instead of
throwing:

- The **error code** (`ErrorCode`) is part of the API. Callers switch on it:
  `Busy` and `Timeout` are worth retrying, `Constraint` and `InvalidArgument`
  are not, `Unavailable` means "this backend is not here".
- The **message** is for humans and logs and may change in any release. Never
  parse it.
- Exceptions from third-party code (libpqxx throws) are caught at the
  boundary and turned into `DbError` (`guarded()` in `pg_repository.cpp`), so
  both backends fail the same way.
- "Not found" for a lookup is **not** an error: `get_game()` returns
  `Result<std::optional<GameRecord>>`. An error means the question could not
  be answered; an empty optional means the answer is "none".
- Destructors never report errors (`~Transaction` rolls back best-effort).
  If an outcome matters, it gets an explicit call (`commit()` returns a
  `Result`).

Adding a new `ErrorCode` value is a **minor** change, but callers with a
`switch` without `default` get a warning; document new codes in the changelog.

## 3. Versioning

ChessCpp uses [Semantic Versioning](https://semver.org): `MAJOR.MINOR.PATCH`.

| Change | Bump |
|---|---|
| Remove or rename a public function, type, field; change a signature or meaning | MAJOR |
| Add a function, a field with a default, an error code, a JSON field, a migration | MINOR |
| Fix a bug without changing the interface | PATCH |

`project(ChessCpp VERSION ...)` in the top-level `CMakeLists.txt` is the single
source of truth. CMake generates `chesscpp/version.hpp` (in the build tree)
from `src/storage/version.hpp.in`, adding the git commit as semver build
metadata: `0.2.0+7dd53b5`, or `0.2.0+7dd53b5-dirty` with uncommitted changes.
`chess_db version` prints it; bug reports should include it.

Three things carry their **own** version numbers, because they outlive a
single build:

1. **The database schema**: `schema_migrations` (one row per applied
   migration). A program refuses a database whose version is *newer* than
   it knows (`ErrorCode::Schema`) instead of misreading it.
2. **The JSON format**: `"format": "chesscpp.games", "version": 1`. Readers
   ignore unknown fields, so adding a field keeps version 1; changing the
   meaning of a field means version 2.
3. **The network protocol** (track 6) follows the same rule: additive changes
   keep the version; old clients ignore what they don't know.

## 4. Evolving without breaking

**Database.** Migrations are append-only: a migration that has shipped is
never edited, because databases in the field already ran it. Prefer additive
changes: migration 4 adds `games.event` with `DEFAULT ''`, so old rows are
valid and an older program that selects explicit columns still works. For a
change that is not additive (renaming a column, splitting a table) use
*expand / migrate / contract* across releases:

1. expand: add the new column, write both old and new;
2. migrate: backfill old rows, switch readers to the new column;
3. contract: in a later major release, drop the old column.

**Structs.** Adding a field with a default initializer is source-compatible
for designated and default initialisation. It is *not* ABI-compatible (the
size changes), which matters for anything built separately: a program linked
against the shared `chess_core`, or a plugin. The plugin interface (track 6)
therefore crosses the boundary in C, and grows only by appending fields that
the host reads after checking `struct_size` (ABI 1.1; see
[versioning.md](api/versioning.md#3-plugin-abi)).

**Interfaces.** Adding a pure virtual function to `GameRepository` breaks
every implementation (including test fakes such as `FlakyRepository`). Add it
with a default implementation that returns `ErrorCode::Unavailable` first;
make it pure in the next major version if needed.

## 5. Deprecation

Nothing public disappears without a release in which it is deprecated:

```cpp
[[deprecated("use list_games(limit, offset); removed in 1.0")]]
Result<std::vector<GameRecord>> all_games();
```

- Say what to use instead and when it goes away.
- Keep it working (usually as a thin wrapper over the replacement) for at
  least one minor release.
- Note it in the changelog under *Deprecated*; remove it only in a MAJOR.
- Build with warnings as errors in CI, so our own code stops using it at once.

The full process, and the worked example in `chess_core`
(`to_game` → `game_from_pgn`), are in [versioning.md](api/versioning.md#5-deprecation-process).

## 6. Checklist for a public change

- [ ] Is it additive? If not, is the major version bumped?
- [ ] Do both backends implement it, and does the contract test cover it?
- [ ] New failure modes mapped to an existing `ErrorCode` (or a new one, documented)?
- [ ] Schema change done as a new migration, tested for upgrade from the previous version?
- [ ] Serialised formats still readable by the previous release?
- [ ] Changelog entry; deprecations marked with `[[deprecated]]`.
