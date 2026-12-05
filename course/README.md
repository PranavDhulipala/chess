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

The rest follow [ROADMAP.md](../ROADMAP.md) and are added track by track.

## Test labels

Each test target carries the track it belongs to, so you can run just one:

```text
ctest --preset release -L track4
```
