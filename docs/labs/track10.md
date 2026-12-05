# Track 10 labs: SIMD, GPU and Python

A worked version of the track-10 lab write-ups. Numbers come from the
reference PC: Intel Core i7-10870H (Comet Lake, 8 cores, AVX2, no AVX-512),
Windows 11, MSVC 19.34, Release (`/O2`); and the same machine under WSL 2
with Ubuntu 24.04 and GCC 14 (`-O3`, Release preset). Redo them on your
machine. Use `--benchmark_repetitions=5` and close the browser first.

## 1. SIMD speedup

`nnue_bench`, random network, positions from random games.
`items_per_second` is positions (or updates) per second.

Windows: median CPU time of 5 runs. WSL: median wall time of 3 runs (CPU
time under WSL 2 came out *above* wall time, so it isn't trustworthy). The
machine was shared with other builds, so treat the last digit as noise.

| benchmark | Windows scalar | Windows AVX2 | speedup | WSL scalar | WSL AVX2 | speedup |
|---|---:|---:|---:|---:|---:|---:|
| `EvaluateFromScratch` (features + refresh + propagate) | 12,556 ns | 2,358 ns | 5.3× | 17,405 ns | 4,903 ns | 3.5× |
| `Propagate` (clipped ReLU + 512→32 + 32→1) | 7,150 ns | 1,074 ns | 6.7× | 10,933 ns | 1,226 ns | 8.9× |
| `IncrementalPushPop` (update 2 accumulators, undo) | 292 ns | 199 ns | 1.5× | 528 ns | 463 ns | 1.1× |
| `IncrementalEvaluate` (push + propagate + pop) | 8,789 ns | 1,350 ns | 6.5× | 10,182 ns | 1,949 ns | 5.2× |

What the table says:

- **Propagate gains the most.** `maddubs` does 32 multiply-adds per
  instruction, and the scalar version of the clipped ReLU (MSVC) does not
  vectorize at all (see section 2).
- **The incremental update gains the least.** The scalar update loops are
  already auto-vectorized (16-byte SSE2), and the work is a handful of
  256-wide int16 adds that are bound by loading the weight rows. AVX2 only
  doubles the vector width, and keeping the accumulator in registers saves
  some stores.
- **Incremental beats from-scratch**, but only on the accumulator part:
  after the update, propagate dominates (about 1,100 of the 1,350 ns with
  AVX2). That is why a real engine spends its SIMD effort on the dense layers.

**Batching on a CPU** (`items_per_second`, positions per second):

| batch | Windows `BatchCpu` | Windows `LoopAuto` (AVX2) | WSL `BatchCpu` | WSL `LoopAuto` (AVX2) |
|---:|---:|---:|---:|---:|
| 1 | 18 k/s | 437 k/s | 13 k/s | 225 k/s |
| 64 | 98 k/s | 443 k/s | 55 k/s | 213 k/s |
| 4096 | 54 k/s | 410 k/s | 38 k/s | 274 k/s |

The SoA batch path **loses** to evaluating positions one by one with AVX2,
by 4–20×. That is the expected result, and the reason to measure:

- It is compiled without `/arch:AVX2`, so its auto-vectorized inner loop is
  SSE2 with uint8 → int32 widening. The AVX2 kernel uses `maddubs` on 32
  bytes at a time.
- With batch 1, the innermost loop runs once: 32 × 512 loops of length 1,
  each paying the vectorized loop's setup.
- With batch 4096, the transposed store `act[i][b]` writes 512 bytes per
  position with a stride of 4 KB (one cache line each), and the activation
  matrix (2 MB) is streamed 32 times.

The layout is the one a GPU wants (thread `b` reads `act[i][b]`, coalesced),
not the one a CPU wants. On a CPU, one position's 512 activations already
fill a few AVX2 registers. Batching would only pay with a blocked layout
(for example 8 or 16 positions interleaved) and an AVX2 inner kernel.

## 2. Auto-vectorization

Reports for the scalar kernels and the batch path, without `/arch:AVX2`.
MSVC: add `/Qvec-report:2` to the file; GCC: `-O3 -fopt-info-vec-optimized`
(and `-fopt-info-vec-missed` for the reasons).

| loop | MSVC 19.34 | GCC 14 |
|---|---|---|
| `kernels_scalar.cpp` copy `dst = src` (20) | vectorized | vectorized (versioned for aliasing) |
| update: add a row (23), subtract a row (27) | vectorized | vectorized (versioned for aliasing) |
| clipped ReLU `clamp(acc, 0, 127)` → uint8 (37) | **not vectorized** (reason 1200: loop-carried dependence it could not rule out) | vectorized |
| layer-1 dot product `sum += input[i] * row[i]` (45) | vectorized | vectorized |
| outer loops over rows / outputs | not vectorized (1106: outer loop) | not vectorized (outer loop) |
| `batch.cpp` accumulator add (55) | vectorized | vectorized |
| transposed store `act[(p*256+h)*n + b]` (57) | not vectorized (1200) | not vectorized (stride n) |
| SoA dense inner loop over positions (73) | vectorized | vectorized (16-byte, plus an 8-byte epilogue) |
| output layer over positions (76) | not vectorized (1200) | vectorized |

Lessons:

- "Versioned for aliasing": GCC emits a runtime check that `dst` and `src`
  don't overlap, plus a scalar fallback. `__restrict` on the pointers
  removes the check.
- The compilers vectorize the same loops differently. The clipped ReLU is a
  one-line loop that GCC handles and MSVC doesn't. The scalar kernel's
  speed therefore depends on the compiler, and an explicit SIMD kernel is
  the only way to get the same code on both.
- Auto-vectorization stops at 16-byte vectors by default (SSE2 is the x86-64
  baseline). `-march=native` / `/arch:AVX2` make the same loops 32 bytes
  wide, but then the binary needs AVX2. That is why the AVX2 kernels are a
  separate file with their own flag and a runtime check.

## 3. The saturation trap

`_mm256_maddubs_epi16(a, b)` multiplies unsigned bytes of `a` by signed bytes
of `b` and adds adjacent pairs into an int16 **with saturation**. The scalar
code adds the same products into an int32 and never saturates. The two
agree only while every pair sum fits in int16:

- With activations clipped to `QA = 127` and weights in -128..127, the worst
  pair is 2 × 127 × 128 = 32,512 ≤ 32,767. Exact.
- With `QA = 255` (the full uint8 range), 2 × 255 × 127 = 64,770. That
  saturates to 32,767, so AVX2 and scalar would disagree as soon as a
  position has enough large activations, and
  `ExtremeWeightsDoNotSaturateDifferently` (all weights at the extremes) is
  the test that would catch it.

Stockfish has the same constraint. It is why its quantized activations stop
at 127, and why the training clamps the layer-1 weights to ±127/64
(`clamp_for_quantization` in `python/nnue_train.py`).

## 4. A lifetime bug across the boundary

`labs/track10/lifetime_lab.cpp` builds the `lifetime_lab` module. `Game` owns
a `std::vector<Position>` and a 12×8×8 float buffer.
`labs/track10/lifetime_demo.py` runs each scenario in a fresh interpreter:
it deletes the game, then allocates ~1,000 blocks of about `sizeof(Game)`
filled with 0xAB, so freed memory really is reused. Windows, Python 3.8:

```text
bug 1: reference policy, game deleted                   exit 1   UnicodeDecodeError: 'utf-8' codec can't decode byte 0x93 in position 35
bug 1b: reference policy, vector reallocated            exit 1   UnicodeDecodeError: 'utf-8' codec can't decode byte 0xc3 in position 35
bug 2: NumPy view with a capsule base, game deleted     ok       pieces: inf (should be 32)
fix 1a: copy                                            ok       'rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1'
fix 1b: reference_internal (keep_alive)                 ok       'rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1'
fix 2: the game is the array's base                     ok       pieces: 32.0 (should be 32)
```

Before the churn was added, bug 1 printed a FEN whose last ranks were
garbage. Bug 2 printed the *right* answer, 32 pieces: the freed block still
held the old bytes. That is the dangerous case, since nothing tells you that
you are reading freed memory.

**Bug 1** is `.def("current_unsafe", &Game::current,
py::return_value_policy::reference)`. `Game::current()` returns `const
Position&`, a reference into the vector. With `reference`, pybind11 wraps
the raw pointer and does not own it. Nothing ties the Python `Position` to
the Python `Game`. After `del game`, the vector's buffer is freed and the
`Position` points into it. `fen()` reads bytes that are no longer a
`Position`: the piece codes become garbage, the FEN string contains bytes
that are not UTF-8, and pybind11's `std::string` → `str` conversion raises.
Bug 1b is the track-2 lab again, across a language boundary: `play()` grows
the vector, it reallocates, and the pointer dangles *while the game is still
alive*.

**Bug 2** is a NumPy array built over `game.planes_` with a `py::capsule`
base whose destructor does nothing. NumPy keeps the base alive, and the base
keeps... nothing. After `del game`, the array's data pointer points into a
freed `Game`; the 0xAB bytes read as floats are huge, so the sum is `inf`.

**The fixes:**

| fix | how | protects against `del game` | against `play()` reallocating |
|---|---|---|---|
| copy (`current`) | default policy for `const T&`: `copy` | yes | yes (Python owns its own `Position`) |
| `reference_internal` (`current_view`) | = `reference` + `keep_alive<0, 1>`: the result holds a reference to `self` | yes | **no**: the Game lives, but its vector moved |
| array base = the Game (`planes`) | `py::array_t(shape, strides, ptr, self)` | yes | yes here (`planes_` is a `std::array` member: it never moves) |

`keep_alive` is about *lifetime*: the owner stays alive. It says nothing about
*aliasing*: the owner can still move or free the internal object while it
is alive. For views into containers that can reallocate, copy, or hand out
something with stable storage.

`python/tests/test_lifetime_lab.py` checks the fixed bindings. It uses
`weakref` to show that `current_view()` keeps the game alive, and that
the game is freed once the view is gone. It also checks that the safe array's
`base is game`.

With AddressSanitizer, the unsafe calls stop at the first bad read. On Linux,
build the module with `-fsanitize=address` and run Python with
`LD_PRELOAD=$(gcc -print-file-name=libasan.so)` (Python itself isn't
instrumented). Expect a `heap-use-after-free` report whose free site is
the `std::vector` deallocation in `~Game`. (Not run for this write-up: the
reference WSL has no `python3-dev`.)

## The trained network

`python/nnue_train.py` (defaults) trains on 30,000 positions from random
games, labelled by material + piece-square tables. It runs 12 epochs of
Adam with batch 256 and takes 154 s on Windows with NumPy 1.24 (OpenBLAS).
The loss falls from 0.019 to 0.0002 (sigmoid-scaled MSE). On 500 positions
the quantized C++ network is 25.7 cp from the labels on average, and
quantization moves it 8.6 cp from the float network. The script checks
that the C++ outputs equal its NumPy integer model *exactly* before it
reports success. `data/nnue/chesscpp-768.nnue` is that network, 410 KB.
