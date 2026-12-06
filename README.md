# ChessCpp

A chess system in modern C++ (C++23): a Qt 6 desktop app that plays and
coaches with the Stockfish engine, an online-play server, an analysis service,
a game database and its own engine with SIMD and GPU evaluation. It is a
complete modern C++ systems-software curriculum: language and standard
library, memory, build and binaries, testing, concurrency, coroutines, Linux,
architecture, networking, security, persistence, production operations,
SIMD, CUDA and Python interop. See [ROADMAP.md](ROADMAP.md).

It is also a **course**: every exercise is marked in the code, and
`tools/make_exercise.py` turns any track into a starter project with TODOs,
tests that define "done", and this repository as the reference solution.
See [course/README.md](course/README.md).

## Status

| Track | State |
|---|---|
| 0. Rules core: move generation, FEN, SAN, draw rules, perft | ✅ |
| 4. Engine client: processes, pipes, threads, queues, cancellation | ✅ |
| 7. Qt app: play vs Stockfish, coach, move ranking, editor, lessons | ✅ first version |
| Everything else | see [ROADMAP.md](ROADMAP.md) |

## Play

**Play**: pick a level (beginner to full strength) and a color. The coach
grades each of your moves (★ best, ✓ good, ?! inaccuracy, ? mistake,
?? blunder) and tells you the best move. Hint, take back, flip, and review
the game with the arrow keys. **Rank all moves** lists every legal move from
best to worst.

**Lessons**: 23 short lessons: castling, en passant, promotion, forks, pins,
skewers, discovered check, classic mates and the main openings.

**Position editor**: set up any position, check that it is legal, and play it
out against Stockfish.

## Build

You need CMake 3.24+, a C++23 compiler, Qt 6.5+ for the app, and Stockfish to
play. Stockfish is GPL-licensed, so its code is not copied into this repo.
Instead, `third_party/stockfish` is a git submodule pinned to Stockfish 17,
the version the tests expect. Get it in one of these ways:

- Build it from the submodule (Linux, WSL, or MSYS2 on Windows):

  ```bash
  git submodule update --init third_party/stockfish
  bash tools/build-stockfish.sh
  ```

  CMake then finds `third_party/stockfish/src/stockfish` without being told.
- Use one you already have: `sudo apt install stockfish`, or a download from
  https://stockfishchess.org. Pass it with `-DCHESSCPP_STOCKFISH=...` or the
  `CHESSCPP_STOCKFISH` environment variable. Either of those takes priority
  over the submodule.

### Windows (Visual Studio 2022)

```powershell
cmake --preset vs2022 -DCMAKE_PREFIX_PATH=C:/Qt/6.8.3/msvc2022_64 -DCHESSCPP_STOCKFISH=C:/path/to/stockfish.exe
cmake --build --preset release
ctest --preset release
build\vs2022\src\ui\Release\ChessCpp.exe
```

Tip: put your paths in a `CMakeUserPresets.json` (ignored by git) that
inherits from `vs2022`.

### Ubuntu 24.04

```bash
sudo apt install cmake ninja-build g++-14 qt6-base-dev stockfish
cmake --preset linux-gcc -DCHESSCPP_STOCKFISH=/usr/games/stockfish
cmake --build --preset linux-gcc
ctest --preset linux-gcc
build/linux-gcc/src/ui/ChessCpp
```

Without Qt, everything except the app still builds (CMake prints a warning).
GitHub Actions builds and tests Windows and Ubuntu on every push.

## Command-line tools

```text
chess_perft 5                      # count positions 5 moves deep from the start
chess_perft 3 <FEN>                # any position; prints a per-move breakdown
ChessCpp --screenshot shot.png --moves e2e4,g1f3 --rank   # app smoke test
```

## Layout

```text
src/core/      Rules of chess. No dependencies, no UI.
src/platform/  Child processes and pipes (Windows and POSIX)
src/util/      Thread-safe bounded queue
src/engine/    UCI parsing, IEngine, UciEngine (Stockfish), FakeEngine
src/app/       App logic without UI: coach, levels, lessons
src/ui/        The Qt 6 app
data/          lessons.json
tests/         Unit tests (ctest; labelled by track: ctest -L track4)
course/        The course: how it works, one guide per track
tools/         make_exercise.py
```
