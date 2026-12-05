# Track 10 · SIMD, GPU and Python: an NNUE evaluator

**You will build** `chess_nnue`, a small NNUE-style neural-network evaluator:

- **One network, several backends.** Portable scalar C++, AVX2 intrinsics
  chosen at run time, a batched CPU path with a structure-of-arrays layout,
  and (optionally) a CUDA kernel. All of them give *bit-identical* results.
- **Incremental updates.** The accumulator is updated on make/unmake with the
  2–4 features a move changes, instead of being recomputed from all pieces.
- **A weights file format.** A small header, a version, little-endian arrays
  and a checksum, with validation on load.
- **The `chesscpp` Python module** (pybind11). It exposes positions, the
  evaluator, and positions as NumPy arrays. A NumPy-only training script
  writes the weights file that C++ loads.

**You will learn**:

- **SIMD:** AVX2 intrinsics, register blocking, saturating arithmetic, and
  runtime CPU dispatch with CPUID/XGETBV. Also the per-file `/arch:AVX2`
  trap (the ODR).
- **The compiler as an optimizer:** auto-vectorization reports, LTO and PGO.
- **GPU thinking:** batching, SoA vs AoS layouts, coalescing, and
  host↔device transfers with streams. You do this part on the CPU when you
  have no GPU.
- **Python/C++ interop:** ownership and lifetimes across the boundary,
  exception translation, the GIL, the buffer protocol, and wheels.

```text
python tools/make_exercise.py --track 10 --out ../track10
```

Everything except CUDA builds on Windows (MSVC) and Linux (GCC 14). The
Python part needs pybind11, which CMake looks for in the Python you point it
at; without it, CMake skips the bindings with a message:

```text
python -m venv build/pyvenv
build/pyvenv/bin/pip install pybind11 numpy pytest scikit-build-core      # Windows: build\pyvenv\Scripts\pip
cmake --preset linux-gcc -DPython_EXECUTABLE=$PWD/build/pyvenv/bin/python
```

Linux needs the Python headers for this: `sudo apt install python3-dev
python3-venv` (in `tools/setup-ubuntu.sh`).

## Background

- **What NNUE is.** NNUE means "efficiently updatable neural network". The
  first layer is huge and sparse: 768 inputs, one per (piece, square), of
  which at most 32 are 1. Its output, the *accumulator*, is the sum of the
  weight rows of the active features. A move changes 2–4 features, so the
  accumulator of a child position is the parent's plus or minus a few rows.
  That costs a few hundred additions instead of a matrix product. The layers
  after it are tiny (512 → 32 → 1) and dense.
- **Perspectives.** The network evaluates "from below": features are
  computed from the side to move's view (the board is flipped for Black, and
  "our" and "their" pieces swap). Both views share one weight matrix, and the
  layer-1 input is `[accumulator(side to move), accumulator(other side)]`.
  A position and its colour-flipped mirror image therefore get exactly the
  same score; there is a test for that.
- **Quantization.** Integers make SIMD fast and the results exact.
  Activations in [0, 1] become 0..127 (`QA`), and layer weights are scaled
  by 64 (`QB`). The accumulator is int16, the layer-1 weights int8, and the
  sums int32. `>> 6` divides `QB` back out. Because every backend does the
  same integer operations, the tests can demand `==`, not "close enough".
- **SIMD with AVX2.** One instruction works on a 256-bit register: 16 int16,
  or 32 int8. The accumulator (256 × int16) is exactly 16 registers, so the
  update keeps all of it in registers while it streams the changed rows
  through (*register blocking*). The dot products use
  `_mm256_maddubs_epi16`, which multiplies u8 × i8, adds pairs, and
  **saturates** to int16. The quantization ranges are chosen so that it
  never saturates (2 × 127 × 128 < 32767).
- **Runtime dispatch.** `/arch:AVX2` lets the *compiler* use AVX2; only the
  CPU knows whether it *has* it. CPUID says whether the CPU supports it, and
  XGETBV whether the OS saves the YMM registers. Only `kernels_avx2.cpp` is
  compiled with the flag, and `Evaluator` chooses its kernel table at run
  time. That file includes no standard headers. Inline functions instantiated
  in it would be compiled with AVX2, and the linker may keep *that* copy for
  everyone (an ODR violation that crashes old CPUs).
- **Batching and layout.** A GPU wants thousands of positions at once.
  `PositionBatch` stores them as a *structure of arrays*: feature slot `k`
  of every position is contiguous. The dense layer then loops over positions
  in its innermost loop, which vectorizes on a CPU and *coalesces* on a GPU
  (neighbouring threads read neighbouring addresses).
- **pybind11.** Every object that crosses the boundary has an owner. A
  `return_value_policy` says who owns a returned C++ object, `keep_alive`
  ties one object's lifetime to another's, and a `shared_ptr` holder shares
  ownership. Long C++ calls release the GIL so that other Python threads
  run. The buffer protocol lets NumPy view C++ memory without copying it.

## Steps

Do them in order. After each step, build and run `ctest -L track10`
(or `nnue_tests` directly) and watch more tests pass.

1. **Features** (`src/nnue/features.hpp/.cpp`): read `feature_index` (the
   perspective flip), then write `dirty_pieces`, which lists what a move changes:
   the mover, captures (including en passant), promotions, and the castling
   rook. Tests: `NnueFeatures.*`.
2. **The weights file** (`src/nnue/network.cpp`): `LittleEndianReader::read`
   (assemble bytes with shifts, never `memcpy` into an int), then
   `parse_network`. Validate everything *before* you trust the payload:
   size, magic, version, shape, payload size, checksum. Tests: `NnueFile.*`.
3. **Scalar kernels** (`src/nnue/kernels_scalar.cpp`): `update_scalar` and
   `propagate_scalar`. They are the reference every other backend must
   match. Tests: `NnueEval.HandComputedNetwork` and friends.
4. **Incremental updates** (`Evaluator::push` in `src/nnue/evaluator.cpp`):
   the child accumulator is the parent's plus the added rows minus the
   removed rows, for both perspectives. Tests: `NnueIncremental.*`. They
   walk the game tree and compare every node with a refresh.
5. **CPU dispatch** (`src/nnue/cpu.cpp`): detect AVX2 (CPUID + XGETBV on
   MSVC, `__builtin_cpu_supports` on GCC). Then read how `kernels_for` in
   `evaluator.cpp` uses it to pick the kernel table.
6. **AVX2 kernels** (`src/nnue/kernels_avx2.cpp`): the register-blocked
   update, the clipped ReLU with `packus` (mind the lane order:
   `permute4x64`), and the `maddubs`/`madd` dot products. Tests:
   `NnueEval.AllBackendsAgreeOnManyPositions` and
   `ExtremeWeightsDoNotSaturateDifferently`.
7. **Batched CPU** (`src/nnue/batch.cpp`): the dense layers over the SoA
   batch, with the loop over positions innermost. Tests: `NnueBatch.*`,
   and the batched check in `AllBackendsAgree…`.
8. **CUDA** (optional, `src/nnue/cuda/cuda_backend.cu`): one block per
   position, one thread per accumulator element, and a warp-shuffle reduction
   for layer 1. See "Running on a CUDA machine" below.
9. **Python bindings** (`src/python/module.cpp`): the buffer protocol for
   `Planes`, and `evaluate_batch` with the GIL released. Read the exception
   translation (`py::register_exception`) and the `shared_ptr` ownership of
   `Network` too. Tests: `python/tests/test_bindings.py` (CTest runs them as
   `python_tests`).
10. **Training** (`python/nnue_train.py`): backpropagation (checked against
    a numerical gradient) and quantization. Then train and load the result
    in C++:
    ```text
    PYTHONPATH=build/linux-gcc/python python python/nnue_train.py --out data/nnue/chesscpp-768.nnue
    ```
    The script itself checks that C++ and its NumPy integer model agree
    exactly. With `--stockfish` it labels positions with
    `$CHESSCPP_STOCKFISH` instead of material + piece-square tables (slow:
    use `--positions 3000`).
11. **The wheel**: `pip install .` from the repository root (scikit-build-core
    builds only the `chesscpp_python` target), then
    `pytest python/tests` against the installed module.

## Using the evaluator from the engine

The engine integration comes later. The API it will use:

```cpp
auto net = nnue::load_network("data/nnue/chesscpp-768.nnue");   // std::expected
nnue::Evaluator eval(*net);                // one per search thread; shares the network
eval.reset(root);                          // at the start of a search
// in the search, around every make/unmake:
eval.push(pos, move); const UndoInfo u = pos.do_move(move);
int score = eval.evaluate_incremental();   // centipawns, side to move
pos.undo_move(move, u); eval.pop();
```

`eval.evaluate(pos)` evaluates from scratch, for anywhere that has no
make/unmake stack.

## Performance: measure, then read what the compiler did

Run the benchmarks in Release (`nnue_bench`, with Google Benchmark
installed):

```text
cmake --build --preset local --target nnue_bench
build\local\Release\nnue_bench.exe --benchmark_filter="Evaluate|Incremental|Propagate"
build/linux-gcc/benchmarks/nnue_bench --benchmark_filter=Batch
```

### Auto-vectorization reports

The scalar kernels are plain loops. Before you write intrinsics, find out
what the compiler already does with them:

```text
# GCC: what was vectorized, and why the rest wasn't
g++-14 -std=c++23 -O3 -Isrc -fopt-info-vec-optimized -c src/nnue/kernels_scalar.cpp -o /dev/null
g++-14 -std=c++23 -O3 -Isrc -fopt-info-vec-missed    -c src/nnue/kernels_scalar.cpp -o /dev/null 2>&1 | head
# ... and again with -mavx2, to see wider vectors

# MSVC (Developer Command Prompt): 5002 = "loop not vectorized" + reason code
cl /std:c++latest /O2 /Isrc /Qvec-report:2 /c src\nnue\kernels_scalar.cpp
cl /std:c++latest /O2 /Isrc /Qvec-report:2 /arch:AVX2 /c src\nnue\kernels_scalar.cpp
```

The guide does not give the answers. Find out yourself which loops
vectorize, why `-O2` and `-O3` differ on GCC 14, and what the int16 wrapping
cast does to the update loop. `docs/labs/track10.md` has the reference
machine's findings.

### LTO

Link-time optimization lets the optimizer inline *across* translation units.
An example is `kernels_->propagate`, called through a pointer that LTO can
sometimes resolve.

```text
cmake --preset linux-gcc -DCHESSCPP_LTO=ON      # sets CMAKE_INTERPROCEDURAL_OPTIMIZATION
```

The option uses `check_ipo_supported`. With MSVC it means `/GL` + `/LTCG`,
with GCC `-flto=auto`. Compare `nnue_bench` with and without it, and expect
little: the hot loops are already inside one file.

### PGO

Profile-guided optimization means: build instrumented, run a representative
workload, then rebuild using the profile. It helps branchy code (move
generation, search) more than the straight-line kernels. With GCC:

```text
# 1. instrumented build, 2. run the workload (writes .gcda files next to the objects)
cmake -B build/pgo -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=g++-14 -DCHESSCPP_BUILD_APP=OFF \
      -DCMAKE_CXX_FLAGS="-fprofile-generate -fprofile-update=atomic"
cmake --build build/pgo --target nnue_bench chess_bench
build/pgo/benchmarks/nnue_bench && build/pgo/benchmarks/chess_bench
# 3. same build directory (the profile is found by object path), now using the profile
cmake build/pgo -DCMAKE_CXX_FLAGS="-fprofile-use -fprofile-correction -Wno-missing-profile"
cmake --build build/pgo --target nnue_bench chess_bench
```

On MSVC, link with `/GENPROFILE`, run, then relink with `/USEPROFILE` (it
needs `/GL`, so `CHESSCPP_LTO=ON`). Report the perft and NNUE numbers before
and after.

## Running on a CUDA machine

The CUDA backend (`src/nnue/cuda/`) builds only where CMake finds `nvcc`.
The tests and benchmarks then add the GPU next to the CPU backends.

**Prerequisites** (Ubuntu 24.04 with an NVIDIA GPU):

- An NVIDIA driver that supports your toolkit: `nvidia-smi` must list the
  GPU. A 550+ driver for CUDA 12.4; a 570+ driver for CUDA 12.8.
- The CUDA toolkit, **12.8 or newer** if you keep GCC 14 as the host
  compiler. Older 12.x releases reject GCC 14. With those, install `g++-13`
  and add `-DCMAKE_CUDA_HOST_COMPILER=g++-13`. Get it from NVIDIA's apt
  repository (`cuda-toolkit-12-8`) or Ubuntu's `nvidia-cuda-toolkit`, then
  put `nvcc` on `PATH`:
  `export PATH=/usr/local/cuda/bin:$PATH`.
- Everything else comes from `bash tools/setup-ubuntu.sh`.
- For profiling: Nsight Systems (`nsys`) and Nsight Compute (`ncu`). Both
  come with the toolkit, or as `nsight-systems` and `nsight-compute`.

**From a fresh clone:**

```text
git clone <repo> ChessCpp && cd ChessCpp
nvidia-smi && nvcc --version
CHESSCPP_STOCKFISH=/usr/games/stockfish cmake --preset linux-gcc-cuda
cmake --build --preset linux-gcc-cuda -j
ctest --preset linux-gcc-cuda -L track10
build/linux-gcc-cuda/benchmarks/nnue_bench --benchmark_filter='Batch|Loop|Cuda'
```

- **`linux-gcc-cuda`** is `linux-gcc` plus `CHESSCPP_CUDA=ON`. Configuring
  *fails* if nvcc is missing, instead of silently skipping the GPU.
- **GPU architectures:** CMake uses `native` (the GPU it sees) when
  `nvidia-smi` works, and otherwise falls back to `all-major`. To pick one
  yourself, pass `-DCMAKE_CUDA_ARCHITECTURES=89` (Ada), `86` (Ampere) and so
  on.
- **Tests:** in `ctest -L track10`, the GPU tests are `NnueCuda.*`. They
  compare the GPU with the scalar backend on more than 2,000 positions, with
  1 and 3 streams, a partly filled batch, and extreme weights.
  `NnueEval.AllBackendsAgreeOnManyPositions` includes the GPU too. If the
  build has CUDA but no device is visible, the GPU tests are *skipped*, not
  passed: read the ctest summary.
- **Benchmarks:**
  - `BM_CudaEndToEnd/<batch>/<streams>` measures one `evaluate` call:
    repack, copy in, kernel, copy out.
  - `BM_CudaTransferOnly/<batch>` measures the copies alone.
  - Compare both with `BM_BatchCpu/<batch>` and `BM_LoopAuto/<batch>` (AVX2
    one by one). `items_per_second` is positions per second everywhere.
  - Expect the GPU to lose for small batches, because a launch plus two
    copies costs ~10–20 µs whatever the size. Find the batch size where it
    starts to win.

**Profiling:**

```text
# Timeline: do copies (H2D/D2H) of one stream overlap the kernel of another?
nsys profile -o nnue --stats=true build/linux-gcc-cuda/benchmarks/nnue_bench \
    --benchmark_filter='CudaEndToEnd/16384/4' --benchmark_min_time=0.5s
nsys-ui nnue.nsys-rep            # or read the --stats tables in the terminal

# One kernel in depth: memory throughput, coalescing, occupancy, warp stalls
ncu --set full -k evaluate_kernel -c 5 -o nnue_kernel build/linux-gcc-cuda/src/nnue/nnue_tests \
    --gtest_filter='NnueCuda.MatchesScalarOnManyPositions'
ncu-ui nnue_kernel.ncu-rep
```

In Nsight Compute, look at three things:

- **Memory Workload Analysis.** The feature transformer reads 512-byte rows:
  are the global loads fully coalesced (sectors per request)?
- **Occupancy.** 256 threads per block and a little shared memory.
- **Warp State Statistics.** Where do the warps wait?

`ncu` may need `sudo` or the `NVreg_RestrictProfilingToAdminUsers=0` driver
option to read the performance counters.

**Without a GPU**, do the same thinking on the CPU. `PositionBatch` and
`evaluate_batch_cpu` use the same layout and loop order the kernel uses.
`BM_BatchCpu` against `BM_LoopAuto` shows what batching and SoA buy (or
cost) on a CPU.

## Definition of done

- `nnue_tests` passes on Windows and Linux, warnings clean, with AVX2
  chosen automatically on an AVX2 machine (`NnueEval.AutoPicksAnAvailableBackend`).
- `python_tests` passes (the bindings, training → C++ load, and the lab's
  fixed bindings), and `pip install .` produces a working wheel.
- `nnue_bench` shows AVX2 beating scalar on the evaluation from scratch and
  the incremental update. Put the numbers in your lab write-up.
- With a GPU: `NnueCuda.*` passes, and you can explain the batch size where
  the GPU overtakes the CPU.

## Labs

1. **SIMD speedup table.** Benchmark scalar vs AVX2 for the
   evaluation from scratch, `propagate`, and incremental push/pop. Then
   batched vs one by one. Explain each ratio: why is the dense layer's
   speedup larger than the update's?
2. **Auto-vectorization.** Use the reports above on `kernels_scalar.cpp`
   and `batch.cpp`, with and without `-mavx2` / `/arch:AVX2`. Which loops
   vectorize? Rewrite one loop that doesn't, so that it does, and measure.
3. **The saturation trap.** In `random_network`, allow layer-1 weights of
   -128 together with activations of 255 (change `QA`), and make
   `ExtremeWeightsDoNotSaturateDifferently` fail. Explain from the
   definition of `_mm256_maddubs_epi16`.
4. **A lifetime bug across the boundary** (`labs/track10/`). Run
   `labs/track10/lifetime_demo.py`. In it, Python keeps a pointer into a dead
   C++ `Game`: through `return_value_policy::reference`, and through a
   NumPy view whose base owns nothing. Explain each output, then explain the
   fixes:
   - copy;
   - `reference_internal` (= `keep_alive<0, 1>`);
   - the Game as the array's base.

   Why does `reference_internal` still not protect against `play()`?
   Optional: build the module with AddressSanitizer and get the report.

Write a short note on each in `docs/labs/track10.md`.

## Interview questions this track answers

- What is SIMD? How does the program choose an AVX2 path at run time, and
  what can go wrong when you compile one file with `-mavx2`?
- Why quantize a neural network for CPU inference? Where can integer
  arithmetic overflow or saturate?
- Structure of arrays or array of structures: which one, and why, for a
  SIMD loop or a GPU kernel?
- What does memory coalescing mean on a GPU? When do host↔device transfers
  dominate, and how do streams hide them?
- What do LTO and PGO do, and when are they worth it?
- In pybind11, who owns an object returned by reference? What do
  `keep_alive` and `reference_internal` do?
- When must a C++ extension release the GIL, and what may it not do while
  the GIL is released?
- How does NumPy see C++ memory without copying, and what keeps that memory
  alive?
