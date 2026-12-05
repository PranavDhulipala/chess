# Changelog

All notable changes to ChessCpp are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project uses
[Semantic Versioning](https://semver.org/spec/v2.0.0.html): while the version
is 0.y.z, a minor bump may break things; from 1.0.0 on, only a major bump may.

What counts as the public interface for versioning: the command-line options
of the programs, the `chess_analyzerd` socket protocol, the plugin C ABI
(`plugin_abi.h`), the on-disk formats (opening book, storage schema) and the
installed `chess::core` CMake package. Internal C++ APIs may change freely.

Add an entry under **Unreleased** with every change a user would notice;
`tools/release.sh X.Y.Z` moves them under the new version when releasing.
No version has been released yet: the first release gets everything below.

## [Unreleased]

### Added
- Track 13, variants and practice: Chess960, King of the Hill, Three-check,
  Atomic and Crazyhouse in `chess_core` (variant perft checked against
  python-chess and Fairy-Stockfish); 28 practice scenarios
  (`data/scenarios.json`), handicaps, game modes with time controls, a timed
  puzzle run. `Position`, `UndoInfo` and `Game` gained members, which breaks
  the `chess::core` ABI: the next release must be a minor bump.
- Track 13, part 2: a New game dialog (variant, Chess960 number, side, time
  control, opponent with automatic fallback to our engine, strength,
  handicap editor), crazyhouse pockets with click and drag drops,
  three-check counters, a King of the Hill centre, a Practice tab with
  scenarios and a timed puzzle run. New `--screenshot` flags: `--variant`,
  `--chess960`, `--side`, `--handicap`, `--time`, `--new-game-dialog`,
  `--practice`, `--puzzle-run`. The Play tab's opponent, level, colour and
  clock boxes moved into the dialog.
- Track 11, security: `chess_security` library (checked arithmetic, bounded
  parsing, nesting limits, `secure_zero`, secrets from the environment or a
  private file, never from the repository), threat model
  (`docs/security/threat-model.md`), hardened TLS contexts (`chess_tls`).
- Track 11: optional Linux sandbox for the engine process (seccomp-bpf
  allowlist, no capabilities, `no_new_privs`, optional user and network
  namespaces): `chess_analyzerd --sandbox-engine`.
- Track 11: opt-in crash reports (`CHESSCPP_CRASH_DIR`): a text backtrace on
  Linux, a minidump on Windows.
- Track 11: fuzz targets for FEN, PGN and the daemon protocol, with seed
  corpora replayed as ordinary tests; the fuzzing lab.
- Track 11, release engineering: `CHESSCPP_HARDEN` and
  `CHESSCPP_REPRODUCIBLE` build options, `tools/check-hardening.sh`,
  `tools/check-reproducible.sh`, `tools/generate-sbom.py` (CycloneDX),
  `tools/release.sh`, the release workflow, Dockerfile and compose file for
  `chess_analyzerd`, Dependabot configuration.
- Track 3: sanitizer, coverage and clang-tidy builds, the installable
  `chess::core` package, golden-file, property and robustness tests, fuzzing
  of FEN and UCI input.
- Track 6: `chess_analyzerd` (epoll, signalfd, timerfd, systemd socket
  activation and notification), mmap'ed opening book, `dlopen` plugins with a
  versioned C ABI, the `chess_analyze` client, a `.deb` package.
- Track 12: persistence (SQLite, optional PostgreSQL) and the `chess_db` tool.
- Track 7: Qt-free `GameController` with a state machine, clocks and
  undo/redo; lessons.
- Track 5: coroutines (`Task`, `Generator`, thread pool) and an Asio engine
  client.
- Tracks 1 and 2: PGN reader and writer, `std::format` support, a
  zero-allocation move generator, arena and pool allocators.

### Changed
- The version is three-part semver (`0.2.0`), defined once in
  `project(ChessCpp VERSION ...)`; the `.deb` and `vcpkg.json` follow it.
- `vcpkg.json` pins a `builtin-baseline`, so a manifest-mode build resolves
  the same library versions everywhere.

### Security
- The daemon rejects requests with control or non-ASCII bytes and FEN
  arguments longer than 128 characters or outside the FEN alphabet.
- Engine output: lines longer than 64 KiB are cut, `multipv` outside 1..256
  and negative depths are rejected, principal variations are capped at 256
  moves.
