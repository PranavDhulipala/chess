# ADR-0003 (API): Semantic versioning per interface, with a deprecation window

- **Status:** accepted (track 12)
- **Context:** ChessCpp has three interfaces that others depend on, with
  different users and lifetimes: the `chess_core` library (compiled and
  linked against), the plugin ABI (binaries built elsewhere) and the
  network protocol (peers running *now*, of other versions). One version
  number for all three would force a "major" for the library whenever the
  protocol moves, or hide protocol breaks behind a library minor. And
  removing things without warning breaks users who had no chance to adapt.

## Decision

- Each interface has its own version: `chess_core` follows semver
  (`MAJOR.MINOR.PATCH`, the project version; SOVERSION = the ABI's major),
  the plugin ABI is `MAJOR.MINOR` (major in the entry symbol, minor in
  `abi_minor`), the protocol is an integer negotiated per connection.
- What counts as breaking is written down per interface, for **both API and
  ABI** (`docs/api/versioning.md`): e.g. a new private member of `Position`
  is MAJOR for the shared library even though no source changes.
- **Deprecation window:** nothing public is removed before it has been
  deprecated for at least one MINOR release. Deprecated = marked
  `[[deprecated("use X instead; removed in 1.0")]]`, still working (a thin
  wrapper), still exported, documented with a migration note, still tested.
- Our own code never calls deprecated APIs. The build is warning-free on
  MSVC `/W4` and GCC `-Wall -Wextra -Wpedantic`; the one deliberate call (the
  test that the old function still works) silences the warning around that
  single line.
- Before 1.0, semver allows breaking minors; we follow the deprecation
  window anyway, so users get the habit (and the warnings) from the start.

First use: `chess::to_game` → `chess::game_from_pgn` (deprecated in 0.3,
removed in 1.0).

## Consequences

- Users can upgrade a MINOR without reading code: at worst, new warnings
  that say exactly what to change.
- The library carries dead weight (old wrappers) for a release or more, and
  the symbol baseline keeps them visible until they go.
- A MAJOR release is a real event: removals, SOVERSION bump, baseline
  update, changelog, all together.
- 0.x has a known gap: the SONAME is `libchess_core.so.0` for every 0.x
  release (see versioning.md); fixed at 1.0.

## Alternatives considered

- **Calendar versioning** (`2026.12`): says when, not whether it's safe to
  upgrade.
- **Never break, never remove** (Windows API style): maximal stability,
  but every mistake is forever. Too costly for a project this young.
- **Remove without deprecation in 0.x**: allowed by semver, but teaches the
  wrong habit, and the users of `chess::core` (the consumer example,
  learners' forks) would break without warning.
