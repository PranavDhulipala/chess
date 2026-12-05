# ChessCpp: notes for coding sessions

ChessCpp is a modern C++ (C++23) systems-software curriculum built around a
chess app, and a Udacity-style course. Read `ROADMAP.md` (what each track
covers) and `course/README.md` (how the course works) before starting.

## Every track delivers

1. **Working code** (this repo is the reference solution), portable to
   Windows (MSVC) and Ubuntu 24.04 (GCC 14) unless the track is Linux-only.
2. **Exercise markers** around the code a learner should write:
   ```cpp
   // BEGIN SOLUTION(track5): one-line task description
   ...reference code...
   // STUB return {};        <- uncommented in the starter so it still compiles
   // END SOLUTION
   ```
   Mark the instructive parts (typically 5–15 blocks per track), not
   boilerplate. Check with `python tools/make_exercise.py --list`, and generate
   a starter (`--track N --out <tmp>`) to confirm the stubs compile.
3. **Tests** (GoogleTest) that define "done": `chess_test(<name> trackN <files>)`
   in CMake labels them, so `ctest --preset local -L trackN` runs one track.
4. **`course/trackNN.md`**: goals, background, ordered steps, definition of
   done, labs, interview questions. Follow `course/track04.md` as the model.
   Add the track to the table in `course/README.md`.
5. **Lab write-ups** where the roadmap asks for them: `docs/labs/trackNN.md`.

## Building on this PC (Windows)

- CMake is not on PATH: prepend
  `C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin`.
- `CMakeUserPresets.json` is gitignored. In a worktree, copy it from
  `C:\Users\prana\ChessCpp\CMakeUserPresets.json`. Then
  `cmake --preset local`, `cmake --build --preset local`, `ctest --preset local`.
- Libraries come from vcpkg in **classic mode** at `C:\Users\prana\vcpkg`
  (installed: gtest, benchmark, asio, sqlite3, nlohmann-json, fmt, openssl,
  libpqxx, prometheus-cpp, opentelemetry-cpp; protobuf/grpc do not build with
  this MSVC, so gRPC work builds and runs on Linux only for now).
  **Do not run `vcpkg install` yourself** (concurrent installs corrupt it):
  if you need another library, say so in your report. spdlog does not build
  with this MSVC (17.4); write small things yourself instead.
- Compiler limits (MSVC 19.34): no `std::print`, `std::generator`,
  `views::enumerate`. Coroutines, `std::expected`, `std::format`, ranges work.
- Optional dependencies: use `find_package(... QUIET)` and skip the target
  with a message if missing, so the core always builds without vcpkg.
- Stockfish: `C:\Users\prana\Chess\engine\stockfish\stockfish-windows-x86-64-universal.exe`
  (tests read `CHESSCPP_STOCKFISH`).
- Qt 6.8.3: `C:\Qt\6.8.3\msvc2022_64`. The app can screenshot itself for
  checks: `ChessCpp --screenshot out.png [--moves e2e4,g1f3] [--rank] [--tab N --lesson N]`.
- Linux: WSL Ubuntu 24.04 is installed (`wsl -d Ubuntu-24.04`, user `pranav`,
  packages from `tools/setup-ubuntu.sh`: GCC 14, clang, CMake 3.28, Qt 6.4,
  gRPC 1.51, gtest, benchmark, asio, sqlite, libpqxx, systemd, Stockfish at
  `/usr/games/stockfish`). Build in the Linux filesystem, not `/mnt/c`:
  `git clone /mnt/c/<worktree> ~/<name>`, then
  `CHESSCPP_STOCKFISH=/usr/games/stockfish cmake --preset linux-gcc && cmake --build --preset linux-gcc -j && ctest --preset linux-gcc`.
  Headless app check: `QT_QPA_PLATFORM=offscreen ./ChessCpp --screenshot out.png`.
  `sudo` needs the user's password: never type it; ask the user for packages.

## Rules

- Keep the dependency direction: `ui → app → engine → core`; core has no
  dependencies. New areas get their own folder under `src/` and library target.
- Warnings clean (`chess_warnings` target: /W4, -Wall -Wextra -Wpedantic).
- Small, reviewable commits on your branch; message ends with the
  Co-Authored-By line. Never push.
- Don't edit another track's files beyond what integration needs; mention
  any such change in your report.
