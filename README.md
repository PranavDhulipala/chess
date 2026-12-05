# ChessCpp

A chess system in modern C++ (C++23): a Qt 6 desktop app that plays and
coaches with the Stockfish engine, an online-play server, an analysis service,
a game database and its own engine with SIMD and GPU evaluation. It is a
complete modern C++ systems-software curriculum: language and standard
library, memory, build and binaries, testing, concurrency, coroutines, Linux,
architecture, networking, security, persistence, production operations,
SIMD, CUDA and Python interop. See [ROADMAP.md](ROADMAP.md).

**Status:** track 0 is done: the rules core (move generation, FEN, SAN,
draw rules), verified with perft against published reference counts. The Qt app
is track 7.

## Build

You need CMake 3.24+ and a C++23 compiler.

### Windows (Visual Studio 2022)

```powershell
cmake --preset vs2022
cmake --build --preset release
ctest --preset release
```

### Ubuntu 24.04

```bash
sudo apt install cmake ninja-build g++-14
cmake --preset linux-gcc
cmake --build --preset linux-gcc
ctest --preset linux-gcc
```

GitHub Actions builds and tests both on every push (`.github/workflows/ci.yml`).

## Try it

```text
chess_perft 5                      # count positions 5 moves deep from the start
chess_perft 3 <FEN>                # any position; prints a per-move breakdown
```

The output matches Stockfish's `go perft` command, which is how you find
move-generation bugs: compare the per-move counts and dig into the first one
that differs.

## Layout

```text
src/core/     Rules of chess. No dependencies, no UI.
  types       Colors, pieces, squares, moves
  position    Board state, legal move generation, make move, FEN
  notation    UCI ("e2e4") and SAN ("Nf3", "O-O", "Qxf7#") conversion
  game        Move history, undo, checkmate/stalemate/draw detection
  perft       Move-generator test and benchmark
apps/         Command-line tools
tests/        Unit tests (run with ctest)
```

## Stockfish

The engine is not bundled (it is GPL-licensed and has its own releases).
Install it separately: `sudo apt install stockfish` on Ubuntu, or download it
from https://stockfishchess.org on Windows.
