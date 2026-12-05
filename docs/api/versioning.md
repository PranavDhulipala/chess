# Versioning, compatibility and deprecation

The policy for the three interfaces that ChessCpp promises to keep stable:
the `chess_core` library, the engine **plugin ABI** and the client/server
**protocol**. It extends [api-design.md](../api-design.md) (sections 3 and 5),
which introduced semantic versioning and `[[deprecated]]` with the storage
layer as the example. The decisions behind it are in the ADRs in this folder
([index](#decision-records)).

Each interface has its **own** version number, because each has different
users who upgrade at different times:

| Interface | Version | Who breaks if we get it wrong | Where the number lives |
|---|---|---|---|
| `chess_core` (C++ API and the ABI of `libchess_core.so` / `chess_core.dll`) | `MAJOR.MINOR.PATCH`, the project version | programs compiled (API) or linked (ABI) against an older release | `project(ChessCpp VERSION ...)`, the library's SOVERSION |
| Plugin ABI (`src/daemon/plugin_abi.h`) | `MAJOR.MINOR` (now 1.1) | plugins compiled years ago, maybe in C or Rust, by someone else | the entry symbol's name (`_v1`) and `abi_minor` |
| Protocol (`src/net/protocol.hpp`, `proto/chess.proto`) | an integer (now 1) | clients and servers of other versions, running right now | `Hello.version` / `Welcome.version` |

## 1. API vs ABI

- **API** (source) compatibility: code that compiled against the old headers
  still compiles, and means the same thing.
- **ABI** (binary) compatibility: a program *already linked* against the old
  shared library still loads and runs with the new one, without recompiling.

They are different promises. Adding a defaulted parameter to a function is
API-compatible (callers still compile) and ABI-breaking (the mangled name
changes; the old symbol disappears). Adding a private member to an exported
class is API-compatible and ABI-breaking (its size changes, and callers
compiled `sizeof` into their code). Renaming a parameter breaks neither.

## 2. `chess_core`

| Change | API | ABI | Bump |
|---|---|---|---|
| New function, new class, new enum *at the end* | compatible | compatible (new symbols) | MINOR |
| New overload | compatible (unless it makes calls ambiguous) | compatible | MINOR |
| Deprecate a function (keep it, exported) | compatible (warns) | compatible | MINOR |
| Remove or rename a function, change a signature, add a defaulted parameter | **breaking** | **breaking** | MAJOR |
| Add / remove / reorder a data member of an exported class or struct (`Position`, `Game`, `Move`, `PgnGame`) | compatible | **breaking** | MAJOR (and a new SOVERSION) |
| Add a virtual function to a class with virtuals | compatible | **breaking** (vtable) | MAJOR |
| Change an `inline` / `constexpr` function's behaviour | compatible | old binaries keep the *old* behaviour (it was compiled into them) | MINOR at most, and say so |
| Fix a bug, same interface | compatible | compatible | PATCH |

Rules:

- `tools/abi/chess_core.symbols` is the list of exported symbols, checked by
  `api.chess_core_symbols` (see [chess_core.md](chess_core.md)). A removed
  line means MAJOR. An added line is fine but must be committed on purpose.
- The SOVERSION (the `.so.N` in the library's `SONAME`) changes exactly
  when the ABI breaks, so the dynamic loader refuses to pair a program with
  an incompatible library instead of crashing later.
- **Before 1.0** (we are at 0.x): semver allows any 0.MINOR to break. We
  still follow the deprecation process below so users get warnings first.
  Known gap: the SOVERSION is the *major* version, so every 0.x release has
  SONAME `libchess_core.so.0`, even one that breaks the ABI. Until 1.0, ship
  the shared library only with the programs built with it (as the `.deb`
  does), or treat `0.MINOR` as the SOVERSION.

## 3. Plugin ABI

A C struct of function pointers behind one versioned entry point
([ADR-0001](ADR-0001-c-abi-for-plugins.md)):

- **Major** = the entry point's name: `chess_plugin_entry_v1`. An
  incompatible change exports `chess_plugin_entry_v2`; a host can look for
  both and keep loading v1 plugins.
- **Minor** = what was appended. Fields are only ever appended to
  `chess_plugin_v1`. The plugin fills `struct_size = sizeof(chess_plugin_v1)`
  *as it was compiled*; the host reads a field only if
  `CHESS_PLUGIN_HAS_FIELD(api, field)` (the struct is long enough to contain
  it). `abi_minor` itself is such a field: a 1.0 plugin doesn't have it, and
  is reported as 1.0.
- A **newer minor** plugin in an older host is fine: the host never looks
  past what it knows.
- Optional functions may be `NULL`. New functions are always optional:
  making one required would refuse every older plugin, which is a major
  change.
- Never reorder, remove, retype or reinterpret a field.

| ABI | Added | Host since |
|---|---|---|
| 1.0 | `abi_major`, `struct_size`, `name`, `description`, `evaluate`, `annotate` | track 6 |
| 1.1 | `abi_minor`, `version` (the plugin's own version string), `explain` (one line about its evaluation) | track 12 |

The tests (`plugin_abi_tests`, Linux) build a plugin against a **frozen copy
of the 1.0 header** (`tests/plugins/plugin_abi_v1_0.h`) and load it into
today's host; that plugin's struct sits right before a guard page, so a host
that read past `struct_size` would crash the test. They also load a "1.7"
plugin with a field this host has never heard of, and check the 1.0 layout at
compile time (`static_assert` on every `offsetof`).

The C++ side (`Plugin`, `PluginHost`) is a pimpl
([ADR-0002](ADR-0002-pimpl-for-library-classes.md)): `plugin_host.hpp` no
longer includes `plugin_abi.h`, so growing the C struct does not recompile
the daemon's other files.

## 4. Protocol

The client/server protocol (track 8) negotiates its version in the first
exchange ([ADR-0005](ADR-0005-protocol-evolution-by-negotiated-version.md)):

- Additive changes that old peers can ignore (a new optional field, a new
  message only sent to peers that asked for it) keep the version.
- Anything an old peer would misread, or must not be sent to it, needs a new
  version, negotiated: the client says the highest version it speaks in
  `Hello.version`; the server answers `Welcome.version = min(client, server)`
  and both use that from then on. A server that cannot speak any common
  version answers `Error{UnsupportedVersion}`.
- A new client talking to an old server that answers `UnsupportedVersion`
  reconnects with the older version (v1) instead of giving up.
- Version 2 (track 12): `Move.trace_id` (for tracing a move across services)
  and `MovePlayed.san`. Sent only when v2 was negotiated.
- A version is supported until a MAJOR release of the server says otherwise,
  announced one minor release ahead, like a deprecation.

## 5. Deprecation process

Nothing public disappears without a release in which it is deprecated.

1. **Add the replacement** first, and move all our own code to it in the same
   change. Our builds use `/W4` and `-Wall -Wextra -Wpedantic` and stay
   warning-free, so a forgotten call shows up at once.
2. **Mark the old one** `[[deprecated("use X instead; removed in 1.0")]]`:
   say what to use and when it goes away. Keep it working, normally as a thin
   wrapper over the replacement, and **keep it exported** (`CHESS_CORE_API`,
   defined in the `.cpp`, not turned into an inline function), so already
   linked programs keep loading: deprecation must not break the ABI.
3. **Document it**: the changelog's *Deprecated* section, this page's
   migration notes, `chess_core.md`.
4. **Keep a test** of the old function's behaviour for the whole window,
   with the warning silenced around that one call only.
5. **Remove it** only in a MAJOR release, at least one MINOR release after
   it was deprecated (the window). Remove its line from
   `tools/abi/chess_core.symbols` in the same commit, and bump the SOVERSION.

For the plugin ABI, "deprecated" means: the host still supports it, new
plugins should not use it, and it goes away only with a new major
(`chess_plugin_entry_v2`). For the protocol: still negotiated, not offered by
new clients.

### Migration notes

**`chess::to_game(const PgnGame&)` → `chess::game_from_pgn(const PgnGame&)`**
(deprecated in 0.3, removed in 1.0). Same behaviour, clearer name: it says
what it converts from, and doesn't read like a sibling of `to_pgn` that goes
the other way. Replace the call; nothing else changes.

```cpp
const chess::Game g = chess::to_game(*pgn);        // warning: 'to_game' is deprecated
const chess::Game g = chess::game_from_pgn(*pgn);  // the same game
```

## 6. Checking ABI compatibility

`tools/abi_check.sh OLD NEW` compares the exported symbols of two builds of a
shared library (Linux). Exit status: **0** compatible (nothing removed;
additions are fine), **1** breaking (something removed or changed), **2**
usage error. It uses `abidiff` (libabigail) if installed, which also sees
type changes when both libraries have debug info; otherwise a sorted,
demangled `nm -D --defined-only` diff, which catches removed functions,
changed C++ signatures and resized exported variables, but not a changed
struct layout or a changed C signature. Run `tools/abi_check.sh --help`.

**Two git revisions** (for example the last release and your branch), each
built as a shared library in its own worktree:

```bash
old=v0.2.0 new=HEAD
for rev in $old $new; do
    git worktree add --detach /tmp/abi-$rev $rev
    cmake -S /tmp/abi-$rev -B /tmp/abi-$rev/build -G Ninja -DCMAKE_BUILD_TYPE=Release \
          -DCHESSCPP_SHARED=ON -DCHESSCPP_BUILD_APP=OFF
    cmake --build /tmp/abi-$rev/build --target chess_core
done
tools/abi_check.sh --filter '^((vtable|typeinfo|typeinfo name|VTT) for |[a-z_]+ )?chess::' \
    /tmp/abi-$old/build/libchess_core.so /tmp/abi-$new/build/libchess_core.so
echo "exit status: $?"
for rev in $old $new; do git worktree remove --force /tmp/abi-$rev; done
```

Compare the same kind of build (both Release, same compiler): the check is
about *your* changes, not the toolchain's. In CI, run it against the last
release tag on every pull request.

## Decision records

| # | Decision |
|---|---|
| [ADR-0001](ADR-0001-c-abi-for-plugins.md) | Plugins use a C ABI (struct of function pointers, versioned entry point), not C++ interfaces |
| [ADR-0002](ADR-0002-pimpl-for-library-classes.md) | Pimpl for library classes with private state that will change; not for hot value types |
| [ADR-0003](ADR-0003-semver-and-deprecation-window.md) | Semantic versioning per interface, with a deprecation window of at least one minor release |
| [ADR-0004](ADR-0004-symbol-visibility-and-export-policy.md) | Hidden visibility by default; exports marked with `CHESS_CORE_API` and pinned by a symbol baseline |
| [ADR-0005](ADR-0005-protocol-evolution-by-negotiated-version.md) | The protocol evolves by a version negotiated in Hello/Welcome |
