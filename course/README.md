# The ChessCpp course

A Udacity-style course: each track gives you a working project with some
parts removed, clear instructions for what to build, tests that tell you
when you're done, and the reference solution for when you're stuck.

## How it works

The repository is the **finished, reference solution**: build it and play.
Every piece of code that is an exercise is wrapped in markers:

```cpp
// BEGIN SOLUTION(track4): Wait for room, push, wake one consumer.
not_full_.wait(lock, [&] { return closed_ || items_.size() < capacity_; });
...
// STUB return false;
// END SOLUTION
```

To start a track, generate a starter copy where those blocks are replaced by
`// TODO(track4): ...` and a stub that still compiles:

```text
python tools/make_exercise.py --list                         # every exercise, by track
python tools/make_exercise.py --track 4 --out ../track4      # starter for track 4
```

Then, in the starter copy:

1. Read `course/trackNN.md`: goals, background, steps, hints.
2. Build and run the tests. The track's tests fail.
3. Fill in the TODOs one step at a time until the tests pass.
4. Do the track's lab(s) and write the short write-up it asks for.
5. Compare with the solution: `git diff --no-index ../track4/src src`
   from the solution checkout, or just open the same file here.

Tracks keep the solutions of the *other* tracks, so you can do them in any
order, but the roadmap order builds up best.

## Tracks

| Track | Guide | Status |
|---|---|---|
| 0. Rules core | (baseline, read the code) | ✅ |
| 1. Modern C++: language + standard library, PGN | [track01.md](track01.md) | ✅ |
| 2. Memory and performance | [track02.md](track02.md) | ✅ |
| 3. Build, binaries, testing, robustness | [track03.md](track03.md) | ✅ |
| 4. Threads: engine client | [track04.md](track04.md) | ✅ |
| 5. Async and coroutines | [track05.md](track05.md) | ✅ |
| 6. Linux systems: chess_analyzerd (Linux only) | [track06.md](track06.md) | ✅ |
| 7. Architecture: Qt app (GameController, state machine, clocks, undo/redo) | [track07.md](track07.md) | ✅ |
| 8. Networking: online play server (TCP framing, TLS, REST, WebSocket, UDP discovery, gRPC) | [track08.md](track08.md) | ✅ |
| 9. Your own engine: alpha-beta, TT, Lazy SMP, UCI, SPRT matches | [track09.md](track09.md) | ✅ |
| 10. SIMD, GPU and Python: NNUE evaluator, AVX2, batching (CUDA optional), pybind11 | [track10.md](track10.md) | ✅ (CUDA path untested without a GPU) |
| 11. Security and release engineering (sandbox, fuzzing: Linux) | [track11.md](track11.md) | ✅ |
| 12. Persistence, API design and production operations | [track12.md](track12.md) | ✅ |
| 13. Game modes, variants and practice | [track13.md](track13.md) | ✅ |
| 10D. Self-play retraining of the NNUE network | (planned) | ⏳ needs the Ubuntu GPU machine for training at scale |
| 14. Deep RL: AlphaZero-style engine (MCTS, PyTorch, ONNX Runtime) | (planned) | ⏳ needs an NVIDIA GPU |

The rest follow [ROADMAP.md](../ROADMAP.md) and are added track by track.

## Putting it together

When the tracks are done, they meet in the desktop app (`src/ui`, with the
Qt-free logic in `src/app`):

- **Choose the opponent** (track 7 + 9 + 10): under *Play against*, play
  Stockfish or our own engine. The *Engine* menu sets our engine's threads
  (Lazy SMP) and switches its evaluation between PeSTO and the NNUE
  network. PeSTO is the default, because in our matches NNUE loses badly;
  [docs/labs/track09.md](../docs/labs/track09.md), section 6, has the
  numbers and the reason.
- **Play online** (track 8): *Play online…* connects to a `chess_server`
  (plain TCP or TLS with a CA file), creates an account or logs in, and
  challenges a player or joins matchmaking. `OnlineGameController` runs the
  client on its own thread and plays the remote side as an `IEngine`.
- **Game database** (track 12): every finished game is saved in SQLite.
  The *Games* tab replays stored games and imports or exports PGN, and the
  coach caches its analysis in the same file.
- **Graceful degradation**: without Stockfish, our engine plays and coaches.
  Without SQLite there is no Games tab, and without `chess_net` no online
  play. The app still builds and runs.

The screenshot check drives all of it:

```text
ChessCpp --screenshot out.png --opponent own --moves e2e4,g1f3
ChessCpp --screenshot games.png --tab 3                     # the Games tab
ChessCpp --screenshot replay.png --tab 3 --open-game        # replay the newest game
ChessCpp --screenshot nosf.png --no-stockfish --moves e2e4  # fallback to our engine
ChessCpp --screenshot online.png --online 127.0.0.1:7878 --online-user alice \
         --online-password pw --online-challenge bob --moves e2e4
ChessCpp --screenshot black.png --side black                # track 13: flipped, the engine moved first
ChessCpp --screenshot zh.png --variant crazyhouse --opponent own --moves e2e4,d2d4
ChessCpp --screenshot handicap.png --handicap knight --new-game-dialog
ChessCpp --screenshot practice.png --practice crazyhouse-drop-mate --moves R@a8
ChessCpp --screenshot run.png --puzzle-run 3
```

Track 13 flags: `--variant chess960|koth|three-check|atomic|crazyhouse`,
`--chess960 N`, `--side white|black|random`,
`--handicap queen|rook|knight|two-pieces|pawn-and-move`, `--time 3+2` (or `-`
for untimed), `--new-game-dialog`, `--practice <scenario id>`,
`--puzzle-run [minutes]`. With `--practice` or `--puzzle-run`, `--moves` go
into the scenario or the run.

The tests for this part are `app_games_tests` and `app_online_tests`
(label `track7`). To build and check everything on a fresh Ubuntu 24.04
machine, follow [docs/ubuntu-fresh-clone.md](../docs/ubuntu-fresh-clone.md).
It also lists the parts that no reference machine could run yet (CUDA,
Docker, live PostgreSQL, clang-19).

## Test labels

Each test target carries the track it belongs to, so you can run just one:

```text
ctest --preset release -L track4
```
