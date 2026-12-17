/**
 * @file nnue_bench.cpp
 * @brief NNUE microbenchmarks: scalar vs AVX2 vs batched CPU vs CUDA.
 *
 *   cmake --build --preset local --target nnue_bench
 *   build/local/Release/nnue_bench.exe
 *   build/linux-gcc-cuda/tests/bench/nnue_bench --benchmark_filter='Batch|Cuda'
 *
 * "items_per_second" is positions per second everywhere, so the rows compare
 * directly. Pin the CPU frequency (or at least close other programs) and use
 * --benchmark_repetitions=5 for numbers you want to write down.
 */

#include <benchmark/benchmark.h>

#include <cstdint>
#include <random>
#include <string>
#include <vector>

#include "core/position.hpp"
#include "nnue/batch.hpp"
#include "nnue/evaluator.hpp"
#include "nnue/features.hpp"
#include "nnue/network.hpp"

#if defined(CHESS_HAS_CUDA)
#include <cuda_runtime.h>

#include "nnue/cuda/cuda_backend.hpp"
#endif

namespace {

using namespace chess;
using namespace chess::nnue;

const std::shared_ptr<Network>& network() {
    static const auto net = random_network(2024);
    return net;
}

// A fixed set of positions from seeded random games.
const std::vector<Position>& positions() {
    static const std::vector<Position> all = [] {
        std::vector<Position> out;
        std::mt19937 rng(7);
        while (out.size() < 16384) {
            Position pos = Position::start();
            for (int ply = 0; ply < 100; ++ply) {
                const auto moves = pos.legal_moves();
                if (moves.empty()) break;
                pos.make_move(moves[rng() % moves.size()]);
                out.push_back(pos);
            }
        }
        out.resize(16384);
        return out;
    }();
    return all;
}

bool skip_unavailable(benchmark::State& state, Backend b) {
    if (backend_available(b)) return false;
    state.SkipWithError("backend not available on this CPU/build");
    return true;
}

// --- one position at a time --------------------------------------------------

// Full evaluation from scratch: refresh both accumulators (~32 rows each) + the dense layers.
void BM_EvaluateFromScratch(benchmark::State& state, Backend b) {
    if (skip_unavailable(state, b)) return;
    const Evaluator eval(network(), b);
    const auto& pos = positions();
    std::size_t i = 0;
    for (auto _ : state) {
        benchmark::DoNotOptimize(eval.evaluate_raw(pos[i]));
        i = (i + 1) % pos.size();
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK_CAPTURE(BM_EvaluateFromScratch, scalar, Backend::Scalar);
BENCHMARK_CAPTURE(BM_EvaluateFromScratch, avx2, Backend::Avx2);

// Only the dense part (clipped ReLU, 512x32, 32x1).
void BM_Propagate(benchmark::State& state, Backend b) {
    if (skip_unavailable(state, b)) return;
    Evaluator eval(network(), b);
    eval.reset(positions()[100]);
    for (auto _ : state) benchmark::DoNotOptimize(eval.evaluate_incremental_raw());
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK_CAPTURE(BM_Propagate, scalar, Backend::Scalar);
BENCHMARK_CAPTURE(BM_Propagate, avx2, Backend::Avx2);

// What a search does per node: push one move (incremental update of 2-4 rows), pop.
void BM_IncrementalPushPop(benchmark::State& state, Backend b) {
    if (skip_unavailable(state, b)) return;
    Evaluator eval(network(), b);
    const Position root = positions()[100];
    const auto moves = root.legal_moves();
    eval.reset(root);
    std::size_t i = 0;
    for (auto _ : state) {
        eval.push(root, moves[i]);
        std::int16_t first = eval.current().values[0][0];
        benchmark::DoNotOptimize(first);
        eval.pop();
        i = (i + 1) % moves.size();
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK_CAPTURE(BM_IncrementalPushPop, scalar, Backend::Scalar);
BENCHMARK_CAPTURE(BM_IncrementalPushPop, avx2, Backend::Avx2);

// Incremental update + evaluation: the per-leaf cost in a search.
void BM_IncrementalEvaluate(benchmark::State& state, Backend b) {
    if (skip_unavailable(state, b)) return;
    Evaluator eval(network(), b);
    const Position root = positions()[100];
    const auto moves = root.legal_moves();
    eval.reset(root);
    std::size_t i = 0;
    for (auto _ : state) {
        eval.push(root, moves[i]);
        benchmark::DoNotOptimize(eval.evaluate_incremental_raw());
        eval.pop();
        i = (i + 1) % moves.size();
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK_CAPTURE(BM_IncrementalEvaluate, scalar, Backend::Scalar);
BENCHMARK_CAPTURE(BM_IncrementalEvaluate, avx2, Backend::Avx2);

// --- batches -------------------------------------------------------------------

PositionBatch make_batch(std::size_t n) {
    PositionBatch batch(n);
    for (std::size_t i = 0; i < n; ++i) batch.add(positions()[i % positions().size()]);
    return batch;
}

// Building the SoA batch (feature extraction) is part of the price of batching.
void BM_BatchBuild(benchmark::State& state) {
    const auto n = static_cast<std::size_t>(state.range(0));
    PositionBatch batch(n);
    for (auto _ : state) {
        batch.clear();
        for (std::size_t i = 0; i < n; ++i) batch.add(positions()[i]);
        benchmark::ClobberMemory();
    }
    state.SetItemsProcessed(state.iterations() * state.range(0));
}
BENCHMARK(BM_BatchBuild)->RangeMultiplier(8)->Range(1, 4096);

// The SoA CPU batch evaluation (batch already built).
void BM_BatchCpu(benchmark::State& state) {
    const auto n = static_cast<std::size_t>(state.range(0));
    const PositionBatch batch = make_batch(n);
    std::vector<std::int32_t> out(n);
    for (auto _ : state) {
        evaluate_batch_cpu(*network(), batch, out);
        benchmark::DoNotOptimize(out.data());
    }
    state.SetItemsProcessed(state.iterations() * state.range(0));
}
BENCHMARK(BM_BatchCpu)->RangeMultiplier(8)->Range(1, 4096);

// The same positions one by one with the best single-position backend, for comparison.
void BM_LoopAuto(benchmark::State& state) {
    const auto n = static_cast<std::size_t>(state.range(0));
    const Evaluator eval(network());
    for (auto _ : state)
        for (std::size_t i = 0; i < n; ++i) benchmark::DoNotOptimize(eval.evaluate_raw(positions()[i]));
    state.SetItemsProcessed(state.iterations() * state.range(0));
    state.SetLabel(std::string(to_string(eval.backend())));
}
BENCHMARK(BM_LoopAuto)->RangeMultiplier(8)->Range(1, 4096);

#if defined(CHESS_HAS_CUDA)

// --- GPU -------------------------------------------------------------------------

bool skip_without_gpu(benchmark::State& state) {
    if (cuda::device_available()) return false;
    state.SkipWithError("no CUDA device");
    return true;
}

// End to end: repack + host->device copy + kernel + device->host copy.
// Args: batch size, number of streams.
void BM_CudaEndToEnd(benchmark::State& state) {
    if (skip_without_gpu(state)) return;
    const auto n = static_cast<std::size_t>(state.range(0));
    const PositionBatch batch = make_batch(n);
    cuda::Device gpu(network()->view(), static_cast<int>(state.range(1)));
    std::vector<std::int32_t> out(n);
    gpu.evaluate(batch.indices().data(), batch.capacity(), n, batch.max_active(), out.data());  // warm-up
    for (auto _ : state) {
        gpu.evaluate(batch.indices().data(), batch.capacity(), n, batch.max_active(), out.data());
        benchmark::DoNotOptimize(out.data());
    }
    state.SetItemsProcessed(state.iterations() * state.range(0));
}
BENCHMARK(BM_CudaEndToEnd)
    ->ArgsProduct({{1, 64, 512, 4096, 16384}, {1, 2, 4}})
    ->UseRealTime();

// Transfer overhead alone: the same bytes the evaluation moves (SoA indices
// in, one int32 per position out), with pinned host memory. Subtract this
// from BM_CudaEndToEnd to estimate the kernel time; for small batches the
// fixed per-call latency (~10 us) dominates everything.
void BM_CudaTransferOnly(benchmark::State& state) {
    if (skip_without_gpu(state)) return;
    const auto n = static_cast<std::size_t>(state.range(0));
    const std::size_t in_bytes = 2 * MaxActive * n * sizeof(std::uint16_t);
    const std::size_t out_bytes = n * sizeof(std::int32_t);
    void* host_in = nullptr;
    void* host_out = nullptr;
    void* dev_in = nullptr;
    void* dev_out = nullptr;
    if (cudaMallocHost(&host_in, in_bytes) != cudaSuccess || cudaMallocHost(&host_out, out_bytes) != cudaSuccess ||
        cudaMalloc(&dev_in, in_bytes) != cudaSuccess || cudaMalloc(&dev_out, out_bytes) != cudaSuccess) {
        state.SkipWithError("CUDA allocation failed");
    } else {
        for (auto _ : state) {
            cudaMemcpy(dev_in, host_in, in_bytes, cudaMemcpyHostToDevice);
            cudaMemcpy(host_out, dev_out, out_bytes, cudaMemcpyDeviceToHost);
        }
        state.SetItemsProcessed(state.iterations() * state.range(0));
        state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(in_bytes + out_bytes));
    }
    cudaFreeHost(host_in);
    cudaFreeHost(host_out);
    cudaFree(dev_in);
    cudaFree(dev_out);
}
BENCHMARK(BM_CudaTransferOnly)->Arg(1)->Arg(64)->Arg(512)->Arg(4096)->Arg(16384)->UseRealTime();

#endif  // CHESS_HAS_CUDA

}  // namespace
