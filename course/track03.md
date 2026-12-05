# Track 3 · Build, binaries, testing and robustness

**You will build** the engineering around the code: `chess_core` as a static
*or* shared library with a proper export header, an installable CMake package
that another project finds with `find_package(chess)`, sanitizer and coverage
builds, a test suite that goes well past "one test per function" (fixtures,
parameterized tables, death tests, mocks, property tests, golden files,
fuzzing), and input validation that turns hostile FEN strings into error
messages instead of crashes.

**You will learn** how compiling and linking really work (and how each one
fails), what a symbol is and who gets to see it, what an ABI is and how to
break one, modern target-based CMake (usage requirements, `install`/`export`,
package config files, presets), what each level of testing is for, how
fuzzers and sanitizers find bugs no reviewer would, and how to validate
untrusted input with explicit limits.

```text
python tools/make_exercise.py --track 3 --out ../track3
```

## Background

- **Compiler vs linker.** The compiler turns one `.cpp` (plus its headers)
  into an object file with *defined* and *undefined* symbols. The linker
  matches them up. "undeclared identifier" is the compiler; "unresolved
  external symbol" (MSVC `LNK2019`) / "undefined reference" (GCC) is the
  linker: something was declared and called but never defined, or not linked.
- **Static vs shared.** A static library (`.lib`/`.a`) is a bag of object
  files copied into each program. A shared library (`.dll`/`.so`) is loaded at
  run time and shared; it has an *interface*: the symbols it exports. On
  Windows nothing is exported unless marked `__declspec(dllexport)`; on Linux
  everything is, unless you compile with `-fvisibility=hidden` and mark what
  you mean with `visibility("default")`. One macro, `CHESS_CORE_API`, hides
  the difference (`src/core/export.hpp`).
- **ABI.** The binary contract between separately compiled pieces: sizes and
  layouts of types, calling conventions, mangled names, vtable layouts. Add a
  member to a struct in a public header and every program compiled against
  the old header now disagrees with the library about where things are. Pimpl
  (a pointer to a private implementation) keeps the layout of the public
  class fixed.
- **Usage requirements.** In modern CMake a target carries what its *users*
  need: `PUBLIC`/`INTERFACE` include directories, definitions
  (`CHESS_CORE_STATIC`), compile features (C++23). Link to the target and you
  get all of it; no global `include_directories`. `install(EXPORT)` writes the
  same information into `chessTargets.cmake` for the installed package.
- **Test levels.** *Unit* tests check one function or class in isolation
  (fast, precise failures). *Integration* tests check pieces together, here:
  install the package and build a separate project against it. *End-to-end*
  tests run the real program as a user would (`chess_perft` and its output).
  Each level catches bugs the others cannot.
- **Fuzzing and sanitizers.** A fuzzer (libFuzzer) mutates inputs millions of
  times, guided by code coverage, looking for crashes. Sanitizers turn silent
  undefined behaviour into loud reports: ASan (out-of-bounds, use-after-free,
  leaks), UBSan (overflow, bad shifts, invalid enum values), TSan (data
  races). A fuzzer with ASan + UBSan and good invariants (`CHESS_CHECK`) is the
  cheapest bug finder there is.

## Steps

Do them in order. After each step, build and run `ctest --preset local -L track3`
and watch more tests pass.

1. **Export header** (`src/core/export.hpp`). Define `CHESS_CORE_API` for
   the three cases: static (`CHESS_CORE_STATIC`, empty), Windows DLL
   (`dllexport` while building, `chess_core_EXPORTS` is defined by CMake;
   `dllimport` otherwise), ELF (`visibility("default")`). The starter's empty
   macro passes the static build; build the shared one to check yours:
   `cmake --preset vs2022-shared` (or `linux-gcc-shared` in WSL) and run its
   tests. Without `dllexport` there is no `chess_core.lib` import library at
   all: read that linker error.
2. **`check_failed`** (`src/core/check.cpp`). Print the expression, message
   and `std::source_location`, then `std::abort()`. Tests:
   `ChecksDeathTest.*` (death tests match stderr against a regex).
3. **FEN text limits** (`src/core/validate.cpp`, `check_fen_text` and
   `check_counter`). Reject over-long input before parsing it, control and
   non-ASCII bytes, the wrong number of fields, and counters that are not
   1 to 6 digits. Tests: `FenInput.*`.
4. **Position consistency** (`check_position`): piece counts, castling
   rights that match the king and rooks, an en passant square that a pawn
   really skipped. Write down why the en passant rule matters (hint:
   `fuzz/corpus/regressions/ep-captures-own-king`). Tests: `FenInput.*` and
   `fuzz.replay_corpus`.
5. **Fuzz target** (`fuzz/fen_uci_fuzzer.cpp`). Feed one input to every
   parser and state invariants with `CHESS_CHECK`: FEN round trips, UCI and
   SAN round trips, every reached position is valid input again. Test:
   `fuzz.replay_corpus` runs it on the saved corpus everywhere; on Linux,
   `cmake --preset linux-clang-fuzz` builds the real fuzzer (see
   `fuzz/CMakeLists.txt` for how to run it). The Clang presets need Clang 19
   (`sudo apt install clang-19 libclang-rt-19-dev clang-tidy-19`): Clang 18
   cannot compile GCC 14's `<expected>`.
6. **Sanitizer flags** (`cmake/ChessBuildOptions.cmake`). Turn
   `CHESSCPP_SANITIZERS` into `-fsanitize=...` compile *and* link options
   (and `/fsanitize=address` for MSVC). Check:
   `cmake --preset linux-gcc-asan`, build, `ctest --preset linux-gcc-asan`;
   the same for `linux-gcc-tsan` (track 4's engine tests must be clean).
7. **Install and export** (`cmake/ChessInstall.cmake`). Install the target
   into an export set, the headers, `chessTargets.cmake`, and a relocatable
   `chessConfig.cmake` + `chessConfigVersion.cmake`. Test: `install.consumer`
   installs into a scratch prefix and builds `examples/consumer/` with
   `find_package(chess)`. Also try it by hand (commands in
   `examples/consumer/CMakeLists.txt`) and look at what got installed.

Then read the tests themselves: they are the other half of this track.

| File | Technique |
|---|---|
| `tests/perft_suite_tests.cpp` | fixture (`TestWithParam`), parameterized test over the perft table, named instances, a node budget (`CHESSCPP_PERFT_NODES=0` runs everything) |
| `tests/property_tests.cpp` | property tests over random legal games; reproducible seeds; why not `std::uniform_int_distribution` |
| `tests/robustness_tests.cpp` | edge-of-limit tests, a regression test, death tests |
| `tests/mock_engine_tests.cpp` | gMock: `StrictMock`, matchers, scripted actions, answering from another thread |
| `tests/golden_tests.cpp` | golden files (`tests/golden/`), `CHESSCPP_UPDATE_GOLDEN=1` to regenerate |
| `CMakeLists.txt` (bottom) | CTest labels (`track3`, `e2e`, `integration`, `fuzz`), timeouts, `PASS_REGULAR_EXPRESSION` |

Useful runs:

```text
ctest --preset local -L track3              # this track
ctest --preset local -L e2e                 # only the end-to-end tests
ctest --preset local -R PerftSuite          # by name
ctest --preset local -L track3 -j 8         # in parallel
```

## Definition of done

- `ctest --preset local` passes, with all `track3` tests.
- The shared build passes too: `vs2022-shared` (Windows) or
  `linux-gcc-shared` (WSL).
- In WSL: `linux-gcc-asan` and `linux-gcc-tsan` test presets pass, and
  `linux-clang-fuzz` fuzzes for a minute without findings.
- `.clang-tidy` is clean on your files (`linux-clang-tidy` preset).
- `docs/labs/track03.md` has your notes on the labs below.

### clang-tidy backlog

`linux-clang-tidy` still reports these as warnings (not errors, see
`WarningsAsErrors` in `.clang-tidy`) on code from earlier tracks. Decide for
each one whether it is a real bug, a deliberate pattern worth a
`// NOLINT(check): reason`, or a style fix; then remove the check from the
exception list so it can never come back.

| Check | Where | Note |
|---|---|---|
| `bugprone-use-after-move` | `src/engine/uci_engine.cpp`, a test | `try_push` moves only on success: correct, but tidy cannot know that |
| `bugprone-empty-catch` | `src/engine/uci_engine.cpp` | a swallowed exception: log it or explain it |
| `clang-analyzer-deadcode.DeadStores` | `src/core/game.cpp` | an initial value that is always overwritten |
| `performance-move-const-arg` | `src/core/game.cpp` | `std::move` of something that cannot be moved |
| `performance-unnecessary-value-param` | `src/engine/uci_engine.cpp` | `std::stop_token` by value (cheap, but say so) |

## Labs

Instructions and space for notes: [docs/labs/track03.md](../docs/labs/track03.md).

1. **Read the binaries.** `dumpbin /exports chess_core.dll` vs
   `nm -C -D --defined-only libchess_core.so`; then rebuild without
   `-fvisibility=hidden` and count again. Find `chess::Position::from_fen` in
   the `.lib` of a static build with `dumpbin /symbols`; undecorate it.
2. **Linker errors on purpose.** Remove `check.cpp` from `chess_core`: read
   the "unresolved external" error. Define `square_name` twice: "duplicate
   symbol". Instantiate a template with a type it does not support: read a
   template error from the bottom up.
3. **Link map.** `/MAP` (MSVC) or `-Wl,-Map=chess_perft.map` (GNU ld): which
   object files from `chess_core.lib` ended up in `chess_perft`, and why not
   all of them?
4. **ODR violation** (`labs/track03/odr`, build with
   `-DCHESSCPP_BUILD_LABS=ON`). Run `lab_odr` and `lab_odr_swapped` in Debug
   and Release. Explain every number.
5. **ABI break** (`labs/track03/abi`). Run `lab_abi_app`: why does the plain
   struct read 42, and why does the pimpl class survive? Run it under ASan.
6. **Fuzz for real** (WSL, `linux-clang-fuzz`). Stub out the en passant
   check in `check_position`, fuzz from the corpus without the
   `regressions/` folder, and time how long libFuzzer needs to find the bug.

## Interview questions this track answers

- What is the difference between a compiler error and a linker error? Give
  an example of each.
- Static or shared library: what are the trade-offs? What does
  `-fvisibility=hidden` buy you?
- What breaks binary compatibility of a C++ library? How does pimpl help, and
  what does it cost?
- What is the One Definition Rule, and why doesn't the linker catch
  violations?
- What do `PUBLIC`, `PRIVATE` and `INTERFACE` mean in
  `target_link_libraries`?
- Unit vs integration vs end-to-end tests: what is each for?
- When do you use a fake and when a mock?
- What is property-based testing? Fuzzing? How are they related?
- What do ASan, UBSan and TSan each find? Why can't you combine ASan and TSan?
- How do you validate untrusted input? Why put limits on length and size?
