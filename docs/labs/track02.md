# Track 2 labs: memory and performance

A worked version of the track-2 lab write-ups. Redo the measurements on your
own machine; numbers below are from the reference PC (Intel i7, Windows 11,
MSVC 19.34, Release, `/O2`).

## 1. Counting allocations

`tests/memory_tests.cpp` replaces the global `operator new` / `operator
delete` with versions that bump an atomic counter. A replacement must be
defined exactly once in the program, outside any namespace; the array forms
call the scalar ones by default, so two functions cover everything we use
(aligned `new` would need its own overloads).

`allocations_during(f)` reads the counter before and after `f`. Gotchas met
while writing the tests:

- `Position::from_fen` allocates (it uses `std::istringstream` and
  `std::string`), so parse FENs *outside* the measured region.
- MSVC Debug builds (`_ITERATOR_DEBUG_LEVEL=2`) allocate a "container proxy"
  per standard container, so `legal_moves()` makes 2 allocations in Debug and
  1 in Release. Measure Release.

| code | heap allocations |
|---|---|
| track 0: `perft(start, 4)` | 9,323 (one `std::vector` per interior node: 1 + 20 + 400 + 8,902) |
| track 2: `perft(start, 4)` | 0 |
| `pos.legal_moves()` | 1 |
| `pos.legal_moves(&arena)` (a `std::pmr::vector` in an `Arena`) | 0 |

## 2. Data layout

| type | `sizeof` | `alignof` | why |
|---|---|---|---|
| `Piece` | 2 | 1 | two `uint8_t` enums |
| `Move` | 12 | 4 | `int from, to` (8) + 2 one-byte enums = 10, padded to a multiple of 4 |
| `PackedMove` | 2 | 2 | 6 + 6 + 4 bits |
| `Bitboard` | 8 | 8 | a strong type costs nothing |
| `MoveList` | 3,080 | 8 | `size_t` + 256 × 12 |
| `Position` | 160 | 8 | 128 (board) + 8 (kings) + 8 (key) + 16 (rest, padded) |

`Square` is an `int` only for API compatibility; as a `uint8_t` a `Move`
would be 4 bytes and a `MoveList` 1 KiB, a quarter of an L1 cache rather
than nearly half of one. `PackedMove` is what you store by the million
(transposition tables, opening books).

## 3. Make/unmake vs copy/make

`BM_CopyMake` and `BM_MakeUnmake` play every legal move of Kiwipete:
both ≈ 21 ns per move. A 160-byte position copies in a few cache lines, so
copying is as cheap as carefully undoing. The win from make/unmake came from
elsewhere: one scratch copy per *node* for the legality test instead of one
per *move*, and no allocation. Lesson: measure the specific change, not the
folklore.

## 4. Profiling: finding the hot spot

Profile `chess_perft 6` with the Visual Studio profiler (*Debug →
Performance Profiler → CPU Usage*, Release build with `/Zi`) or, on Linux:

```text
perf record -g build/linux-gcc/chess_perft 6
perf report            # or: perf report --no-children --sort symbol
```

The steps taken, with their measurements:

| change | perft(5) start | nodes/s |
|---|---|---|
| track 0: vector + copy per move + king search over 64 squares | 0.51 s | 9.6 M |
| MoveList, make/unmake, cached king squares, attack tables | 0.46 s | 10.6 M |
| skip the legality test for moves that can't expose the king | 0.29 s | 16.7 M |

The second row surprised: removing allocations alone barely helped. The
remaining cost is the legality test: `is_attacked` (eight ray walks plus the
leaper tables) runs once per pseudo-legal move, i.e. for every leaf in a
bulk-counted perft. Confirm it in your profiler: it should top the inclusive
time below `generate`. The fix was algorithmic: when not in check, a move can only be illegal
if it is a king move, en passant, or the moving piece stands on a line through
its own king (a possible pin). Everything else skips the test.

Next hot spot (left as an exercise): `generate_pseudo_legal` scans all 64
squares; piece lists or bitboards per piece type remove that scan (the
magic-bitboard step on the roadmap).

## 5. Crash lab: a dangling reference

`labs/track02/dangling_reference.cpp` holds `const Position& before =
game.position()` across five `play()` calls. `Game` stores positions in a
`std::vector`, which reallocates as it grows, so `before` ends up pointing
into freed memory.

- **Release, no sanitizer:** prints *"the old position has 16 moves"*. The
  start position has 20. No crash, just a wrong answer: the worst kind.
- **Debug, no sanitizer:** the MSVC debug heap fills freed memory with
  `0xDD`, so the "king square" becomes garbage and the program stops in a
  debug check far away from the real bug (on the reference PC it waited on a
  debug-assertion dialog). Better than a wrong answer, but it points at the
  symptom, not the cause.
- **AddressSanitizer** turns it into an immediate, explained failure:
  `heap-use-after-free`, with three stacks: the bad read (in `main`), the
  free (inside `std::vector`'s reallocation, called from `Game::play`) and
  the original allocation.

How to build with ASan:

```text
# MSVC (see the note below about older Visual Studio on new Windows)
cmake -S . -B build/asan -G "Visual Studio 17 2022" -A x64 -DCHESSCPP_BUILD_APP=OFF ^
      "-DCMAKE_CXX_FLAGS=/fsanitize=address /Zi /EHsc /DWIN32 /D_WINDOWS /GR"
cmake --build build/asan --config RelWithDebInfo --target lab_dangling_reference
# Put clang_rt.asan_dynamic-x86_64.dll (in the MSVC bin\Hostx64\x64 folder) on PATH, then run.

# Linux (GCC or Clang)
cmake -S . -B build/asan -G Ninja -DCMAKE_BUILD_TYPE=Debug \
      -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -g"
cmake --build build/asan && ./build/asan/lab_dangling_reference
```

Note on the reference PC: the build works, but the ASan runtime of MSVC
19.34 (VS 17.4) fails to start on this (newer) Windows 11 build: the program
exits with `STATUS_DLL_INIT_FAILED` (0xC0000142) before `main`, even with
`clang_rt.asan_dynamic-x86_64.dll` next to the exe. The runtime patches
Windows internals that newer builds changed; update Visual Studio, or run the
Linux steps in WSL. (GoogleTest discovery fails the same way for ASan-built
test programs, since it runs them.)

**Fixing the API.** Options, best first:

1. `Position position() const` by value: 160 bytes, no allocation; callers
   can't hold a dangling reference. (What the Qt app wants anyway.)
2. Keep the reference but document "invalidated by `play` / `undo`", like
   `std::vector::operator[]`. Cheap but relies on every caller reading docs.
3. Store positions in a `std::deque` (no reallocation of existing elements
   on `push_back`): references stay valid until `undo` pops them.

The code keeps option 2 for now, because track 7's UI uses the reference;
changing it is a cross-track decision.

## 6. Leak lab (Linux)

A `shared_ptr` cycle (two nodes owning each other) is never freed. Build
with `-fsanitize=address` (LeakSanitizer is on by default on Linux) or run
under `valgrind --leak-check=full`; both report the two blocks as "definitely
lost" (indirectly, for the second). Break the cycle by making the back edge a
`weak_ptr`. MSVC's ASan has no leak detection; on Windows use the CRT debug
heap (`_CrtSetDbgFlag(_CRTDBG_ALLOC_MEM_DF | _CRTDBG_LEAK_CHECK_DF)`) in a
Debug build.

## 7. Tools at a glance

| tool | finds | Windows | Linux |
|---|---|---|---|
| AddressSanitizer | use-after-free, overflows, double free | `/fsanitize=address` | `-fsanitize=address` |
| UndefinedBehaviorSanitizer | signed overflow, bad shifts, misaligned access | — | `-fsanitize=undefined` |
| LeakSanitizer / Valgrind | leaks | CRT debug heap | `-fsanitize=address`, `valgrind` |
| CPU profiler | hot spots | VS Performance Profiler | `perf`, `hotspot` |
| Google Benchmark | precise microbenchmarks | `chess_bench` | `chess_bench` |
