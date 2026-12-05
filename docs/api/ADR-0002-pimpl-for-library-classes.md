# ADR-0002 (API): Pimpl for library classes whose private state will change; not for hot value types

- **Status:** accepted (track 12)
- **Context:** In C++, a class's private members are in its header. Every
  file that includes it compiles the class's size and member offsets into
  itself. Changing a private member therefore recompiles all users (slow
  builds) and, across a shared-library boundary, breaks the ABI: a program
  built against the old layout allocates the old size. ABI 1.1 of the plugin
  interface was the trigger: the `Plugin` wrapper had to store new fields,
  and its header included `plugin_abi.h` (the whole C struct) only for a
  private pointer.

## Decision

Use the pimpl idiom ("pointer to implementation") for classes that

1. are part of an interface other code compiles against, and
2. hold private state that is expected to change, or that drags
   implementation headers in (C structs, `<dlfcn.h>`, third-party types),
   and
3. are not created or copied in a hot loop.

`Plugin` and `PluginHost` (`src/daemon/plugin_host.hpp`) are now pimpls:
the header declares `struct Impl; std::unique_ptr<Impl> impl_;`, and all
data lives in `plugin_host.cpp`. The header no longer includes
`plugin_abi.h` (a test checks this), `plugins()` returns
`std::span<const Plugin>` instead of exposing the container, and both
classes are one pointer in size (`static_assert`).

The special members (destructor, moves) are declared in the header and
defined in the `.cpp` with `= default`, where `Impl` is complete; otherwise
`unique_ptr<Impl>`'s deleter would be instantiated on an incomplete type.

Do **not** use pimpl for value types on the hot path: `Position`, `Move`,
`Bitboard`, `MoveList`. A `Position` is copied millions of times per
second in perft and search; a heap allocation per copy would cost more than
the whole move generator. For those, the layout *is* part of the ABI
(documented in `docs/api/chess_core.md`), and changing it is a MAJOR release.

## Consequences

- Plugin ABI 1.1 changed `Plugin`'s data without changing its header's
  layout; the next change won't either. Daemon files that include
  `plugin_host.hpp` no longer recompile when `plugin_abi.h` changes.
- One allocation per plugin and one extra indirection per call: nothing next
  to a call through a `dlopen`ed function pointer.
- A moved-from `Plugin` has no `Impl`: it may only be destroyed or assigned
  to (as for most move-only types).
- Copying would need a deep copy written by hand; these classes are
  move-only anyway (they own `dlopen` handles).

## Alternatives considered

- **Abstract interface + factory** (`GameRepository` + `open_*()`, storage):
  the same insulation, plus substitutability (test fakes). Chosen there
  because there are several implementations; here there is one, so pimpl is
  simpler and keeps value semantics (no `unique_ptr<Interface>` at call sites).
- **Fixed reserved space** (`char reserved_[64]` in the class): no
  allocation, but a guess about the future, and UB-prone placement tricks.
- **Leave it**: acceptable for code only ever built together, which the
  daemon is today. We chose pimpl because the wrapper sits exactly on the
  boundary that is meant to evolve.
