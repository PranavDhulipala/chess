// Batched NNUE evaluation with CUDA (track 10B, optional).
//
// UNTESTED IN THE REFERENCE BUILD: neither reference machine has nvcc. The
// code follows the same integer arithmetic as the CPU kernels, so the
// "every backend gives identical outputs" test (tests/nnue_tests.cpp) is the
// check to run first on a machine with a GPU.
//
// Mapping: one thread block per position, one thread per accumulator element
// (Hidden = 256 threads).
//   - Feature transformer: thread h sums column h of the active rows. The 256
//     threads of a block read one row's 256 adjacent int16: one coalesced
//     512-byte transaction per row. The feature index itself is the same
//     address for every thread of the block (a broadcast).
//   - Layer 1: each warp computes some of the 32 outputs; the 32 lanes split
//     the 512 inputs (adjacent lanes read adjacent bytes) and combine their
//     partial sums with warp shuffles.
//   - Output layer: 32 multiply-adds, done by one thread.
//
// Host side: the batch is cut into chunks; each chunk goes through
// copy-in -> kernel -> copy-out on one of several streams, so the copies of
// one chunk overlap with the kernel of another. Pinned (page-locked) host
// buffers make the asynchronous copies truly asynchronous.
//
// Profile with Nsight Systems (the timeline: are copies and kernels
// overlapping?) and Nsight Compute (one kernel: memory throughput, occupancy).

#include "nnue/cuda/cuda_backend.hpp"

#include <cuda_runtime.h>

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace chess::nnue::cuda {

namespace {

void check(cudaError_t err, const char* what) {
    if (err != cudaSuccess) throw std::runtime_error(std::string("CUDA: ") + what + ": " + cudaGetErrorString(err));
}
#define CHESSCPP_CUDA_CHECK(expr) check((expr), #expr)

constexpr int ThreadsPerBlock = Hidden;  // one thread per accumulator element
constexpr int WarpSize = 32;
constexpr int Warps = ThreadsPerBlock / WarpSize;
constexpr std::size_t ChunkPositions = 1024;  // positions per stream chunk
constexpr std::uint16_t Padding = 0xFFFF;

__device__ int clipped_relu(int x) { return x < 0 ? 0 : (x > QA ? QA : x); }

// BEGIN SOLUTION(track10): The CUDA kernel: one block per position, thread h owns accumulator element h; warp-shuffle reduction for layer 1.
__global__ void evaluate_kernel(const std::int16_t* __restrict__ ft_bias, const std::int16_t* __restrict__ ft_weights,
                                const std::int32_t* __restrict__ l1_bias, const std::int8_t* __restrict__ l1_weights,
                                const std::int8_t* __restrict__ out_weights, std::int32_t out_bias,
                                const std::uint16_t* __restrict__ indices, int stride, int count, int max_active,
                                std::int32_t* __restrict__ out) {
    __shared__ std::uint8_t act[2 * Hidden];
    __shared__ std::int32_t hidden[L1];

    const int b = blockIdx.x;
    if (b >= count) return;  // the whole block leaves together: no thread misses a __syncthreads
    const int h = threadIdx.x;

    for (int p = 0; p < 2; ++p) {
        std::int16_t acc = ft_bias[h];
        for (int k = 0; k < max_active; ++k) {
            const std::uint16_t idx = indices[(p * MaxActive + k) * stride + b];
            if (idx != Padding) acc = static_cast<std::int16_t>(acc + ft_weights[idx * Hidden + h]);
        }
        act[p * Hidden + h] = static_cast<std::uint8_t>(clipped_relu(acc));
    }
    __syncthreads();

    const int warp = h / WarpSize;
    const int lane = h % WarpSize;
    for (int j = warp; j < L1; j += Warps) {
        int sum = 0;
        for (int i = lane; i < 2 * Hidden; i += WarpSize) sum += act[i] * l1_weights[j * 2 * Hidden + i];
        for (int offset = WarpSize / 2; offset > 0; offset /= 2) sum += __shfl_down_sync(0xFFFFFFFFu, sum, offset);
        if (lane == 0) hidden[j] = clipped_relu((l1_bias[j] + sum) >> QBShift);
    }
    __syncthreads();

    if (h == 0) {
        int o = out_bias;
        for (int j = 0; j < L1; ++j) o += hidden[j] * out_weights[j];
        out[b] = o;
    }
}
// STUB __global__ void evaluate_kernel(const std::int16_t*, const std::int16_t*, const std::int32_t*, const std::int8_t*,
// STUB                                 const std::int8_t*, std::int32_t, const std::uint16_t*, int, int count, int,
// STUB                                 std::int32_t* out) {
// STUB     if (static_cast<int>(blockIdx.x) < count && threadIdx.x == 0) out[blockIdx.x] = 0;
// STUB }
// END SOLUTION

template <class T>
T* device_copy(const T* host, std::size_t n) {
    T* dev = nullptr;
    CHESSCPP_CUDA_CHECK(cudaMalloc(&dev, n * sizeof(T)));
    CHESSCPP_CUDA_CHECK(cudaMemcpy(dev, host, n * sizeof(T), cudaMemcpyHostToDevice));
    return dev;
}

}  // namespace

bool device_available() {
    int n = 0;
    return cudaGetDeviceCount(&n) == cudaSuccess && n > 0;
}

struct Device::Impl {
    // Weights on the device.
    std::int16_t* ft_bias = nullptr;
    std::int16_t* ft_weights = nullptr;
    std::int32_t* l1_bias = nullptr;
    std::int8_t* l1_weights = nullptr;
    std::int8_t* out_weights = nullptr;
    std::int32_t out_bias = 0;

    // One staging area per stream: pinned host buffers and device buffers.
    struct Lane {
        cudaStream_t stream = nullptr;
        std::uint16_t* host_indices = nullptr;  // pinned
        std::int32_t* host_out = nullptr;       // pinned
        std::uint16_t* dev_indices = nullptr;
        std::int32_t* dev_out = nullptr;
        std::int32_t* result = nullptr;  // where host_out goes when the chunk is done
        std::size_t pending = 0;         // positions in flight on this stream
    };
    std::vector<Lane> lanes;

    void finish(Lane& lane) {
        if (lane.pending == 0) return;
        CHESSCPP_CUDA_CHECK(cudaStreamSynchronize(lane.stream));
        std::memcpy(lane.result, lane.host_out, lane.pending * sizeof(std::int32_t));
        lane.pending = 0;
    }

    ~Impl() {
        // No exceptions from a destructor: ignore errors while freeing.
        for (Lane& lane : lanes) {
            if (lane.stream) cudaStreamSynchronize(lane.stream);
            cudaFreeHost(lane.host_indices);
            cudaFreeHost(lane.host_out);
            cudaFree(lane.dev_indices);
            cudaFree(lane.dev_out);
            if (lane.stream) cudaStreamDestroy(lane.stream);
        }
        cudaFree(ft_bias);
        cudaFree(ft_weights);
        cudaFree(l1_bias);
        cudaFree(l1_weights);
        cudaFree(out_weights);
    }
};

Device::Device(const NetworkView& net, int streams) : impl_(std::make_unique<Impl>()) {
    if (streams < 1) streams = 1;
    Impl& d = *impl_;
    d.ft_bias = device_copy(net.ft_bias, Hidden);
    d.ft_weights = device_copy(net.ft_weights, static_cast<std::size_t>(Inputs) * Hidden);
    d.l1_bias = device_copy(net.l1_bias, L1);
    d.l1_weights = device_copy(net.l1_weights, static_cast<std::size_t>(L1) * 2 * Hidden);
    d.out_weights = device_copy(net.out_weights, L1);
    d.out_bias = net.out_bias;

    const std::size_t index_count = 2 * MaxActive * ChunkPositions;
    d.lanes.resize(static_cast<std::size_t>(streams));
    for (Impl::Lane& lane : d.lanes) {
        CHESSCPP_CUDA_CHECK(cudaStreamCreateWithFlags(&lane.stream, cudaStreamNonBlocking));
        CHESSCPP_CUDA_CHECK(cudaMallocHost(&lane.host_indices, index_count * sizeof(std::uint16_t)));
        CHESSCPP_CUDA_CHECK(cudaMallocHost(&lane.host_out, ChunkPositions * sizeof(std::int32_t)));
        CHESSCPP_CUDA_CHECK(cudaMalloc(&lane.dev_indices, index_count * sizeof(std::uint16_t)));
        CHESSCPP_CUDA_CHECK(cudaMalloc(&lane.dev_out, ChunkPositions * sizeof(std::int32_t)));
    }
}

Device::~Device() = default;

void Device::evaluate(const std::uint16_t* indices, std::size_t stride, std::size_t count, int max_active,
                      std::int32_t* out) {
    Impl& d = *impl_;
    std::size_t next_lane = 0;
    for (std::size_t start = 0; start < count; start += ChunkPositions) {
        const std::size_t n = std::min(ChunkPositions, count - start);
        Impl::Lane& lane = d.lanes[next_lane];
        next_lane = (next_lane + 1) % d.lanes.size();
        d.finish(lane);  // its pinned buffers are about to be reused

        // Repack this chunk's slice of the SoA array: [2][MaxActive][n].
        for (int s = 0; s < 2 * MaxActive; ++s)
            std::memcpy(lane.host_indices + static_cast<std::size_t>(s) * n, indices + static_cast<std::size_t>(s) * stride + start,
                        n * sizeof(std::uint16_t));
        const std::size_t index_bytes = 2 * MaxActive * n * sizeof(std::uint16_t);
        CHESSCPP_CUDA_CHECK(cudaMemcpyAsync(lane.dev_indices, lane.host_indices, index_bytes, cudaMemcpyHostToDevice, lane.stream));
        evaluate_kernel<<<static_cast<unsigned>(n), ThreadsPerBlock, 0, lane.stream>>>(
            d.ft_bias, d.ft_weights, d.l1_bias, d.l1_weights, d.out_weights, d.out_bias, lane.dev_indices,
            static_cast<int>(n), static_cast<int>(n), max_active, lane.dev_out);
        CHESSCPP_CUDA_CHECK(cudaGetLastError());  // launch errors (bad configuration, ...)
        CHESSCPP_CUDA_CHECK(cudaMemcpyAsync(lane.host_out, lane.dev_out, n * sizeof(std::int32_t), cudaMemcpyDeviceToHost, lane.stream));
        lane.result = out + start;
        lane.pending = n;
    }
    for (Impl::Lane& lane : d.lanes) d.finish(lane);
}

}  // namespace chess::nnue::cuda
