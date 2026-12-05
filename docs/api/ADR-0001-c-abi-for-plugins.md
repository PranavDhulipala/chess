# ADR-0001 (API): Plugins use a C ABI, not C++ interfaces

- **Status:** accepted (track 6; extended to ABI 1.1 in track 12)
- **Context:** `chess_analyzerd` loads evaluation plugins with `dlopen`.
  Plugins are built separately from the host: by other people, at other
  times, with other compilers, possibly in other languages. The host must
  keep loading old plugins after it is upgraded, and must not crash on a
  plugin built for an interface it doesn't know.

## Decision

The boundary is C (`src/daemon/plugin_abi.h`):

- one exported symbol, `chess_plugin_entry_v1(uint32_t host_abi_major)`,
  returning a pointer to a `chess_plugin_v1` struct of plain data and
  function pointers (`const char*`, integers, `size_t`, caller-provided
  buffers);
- the **major** version is in the symbol's name, so an incompatible ABI
  can't be loaded by mistake; the plugin also refuses a host major it
  doesn't serve;
- the **minor** version grows by **appending** fields. The plugin records
  `struct_size` as it was compiled, and the host reads a field only if
  `CHESS_PLUGIN_HAS_FIELD` says it's there. Every new function is optional
  (`NULL` allowed);
- strings go out through caller-owned buffers, so nothing allocated on one
  side is freed on the other; no exceptions, no `exit()`, no kept pointers.

The C++ wrapper (`Plugin`, `PluginHost`) turns this into
`std::optional<int>` and `std::string` on the host side only.

## Consequences

- A plugin compiled against the 1.0 header loads in the 1.1 host and
  behaves the same (`plugin_abi_tests`, with a guard page after the old
  struct to prove the host never reads past it). A plugin from a future
  minor loads too.
- Plugins can be written in C (ours are), Rust, Zig, or C++ with
  `extern "C"`; the compiler and standard library on each side don't matter.
- Writing a plugin is more verbose than implementing a C++ interface, and
  type safety stops at the boundary: the host validates what it gets
  (non-null name and evaluate, `abi_major`, `struct_size`).
- Some changes are impossible within v1 (changing a signature, making a
  function required). They need `chess_plugin_entry_v2`; a host can support
  v1 and v2 side by side during a transition.

## Alternatives considered

- **Abstract C++ class + factory** (`class IEvaluator { virtual int
  evaluate(std::string_view) = 0; }`): pleasant to write, but the vtable
  layout, `std::string_view`'s layout, exception handling and RTTI are tied
  to one compiler and standard library. Adding a virtual function shifts the
  vtable and silently breaks every old plugin. Fine inside one build (the
  storage `GameRepository`, track 12 part 1), wrong across separately built
  binaries.
- **Version negotiation by a separate `get_version()` symbol**: two symbols
  to keep consistent; the struct already carries its version and size.
- **Out-of-process plugins (a protocol over a pipe or socket)**: the most
  isolation (a crashing plugin can't take the daemon down) and language
  freedom, at the cost of latency per evaluation. A good next step if
  third-party plugins become untrusted (track 11), not needed now.
