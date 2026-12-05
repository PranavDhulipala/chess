# ADR-0004 (API): Hidden by default; exports marked with `CHESS_CORE_API` and pinned by a baseline

- **Status:** accepted (track 3 introduced the macro; track 12 adds the baseline)
- **Context:** On ELF (Linux), every non-static symbol of a shared library
  is exported by default: internal helpers become part of the ABI by
  accident, users can call them, the dynamic symbol table grows, calls
  inside the library go through the PLT and can be interposed, and nothing
  stops an export from disappearing in the next release. Windows DLLs have
  the opposite default (nothing exported without `dllexport`). We want one
  rule that works on both, and a check that the rule is followed.

## Decision

- `chess_core` is compiled with hidden visibility
  (`CXX_VISIBILITY_PRESET hidden`, `VISIBILITY_INLINES_HIDDEN ON`).
- The public API is marked with `CHESS_CORE_API` (`src/core/export.hpp`):
  `visibility("default")` on ELF, `__declspec(dllexport/dllimport)` on
  Windows, empty for the static build. Mark free functions and whole
  classes; never mark anything in `detail` or a `.cpp`-local helper.
- The resulting export list is **committed**:
  `tools/abi/chess_core.symbols`, demangled and sorted, filtered to
  `chess::` symbols. The ctest `api.chess_core_symbols` (Linux, shared build)
  runs `tools/abi_check.sh --strict` against it: a missing symbol is a
  break, an unexpected one is an accident. Either fails the test; an
  intended change updates the file in the same commit, so reviewers see it.
- Plugins follow the same rule: built with `-fvisibility=hidden`, exporting
  only `chess_plugin_entry_v1` (`CHESS_PLUGIN_EXPORT`).

## Consequences

- The ABI is exactly what is listed; reviewing an ABI change means reading
  a diff of a text file.
- The baseline depends on the toolchain (GCC 14 + libstdc++ on Ubuntu
  24.04): demangled names, `[abi:cxx11]` tags. Regenerate it when the
  reference toolchain changes, in a commit of its own.
- Standard-library template instantiations that GCC exports as weak symbols
  (`std::vector<chess::Move>::...`) are filtered out: they are not our API.
- Windows has no equivalent test yet (it would read `dumpbin /exports`);
  the same macro guarantees the same set in practice.
- `nm` sees names, not types: a changed struct layout keeps every name.
  `abidiff` (when installed) and the rules in versioning.md cover that.

## Alternatives considered

- **Default visibility + a linker version script** (`*.map` listing
  exports, or `local: *`): precise and supports symbol versioning
  (`chess_core_1.0`), but a second list to maintain by hand, ELF only, and
  C++ names in it need wildcards. Worth adding at 1.0 for symbol versioning.
- **Export everything** (the ELF default, or
  `WINDOWS_EXPORT_ALL_SYMBOLS`): no work, no control; every helper becomes
  a promise.
- **Check with `abidiff` against the last release only**: needs libabigail
  and debug builds of both; we use it when available (`abi_check.sh`), but a
  committed baseline also works offline and in review.
