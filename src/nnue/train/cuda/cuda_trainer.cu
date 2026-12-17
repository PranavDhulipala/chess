/**
 * @file cuda_trainer.cu
 * @brief The NNUE training step on the GPU: the same math as backprop.cpp
 *        and adam.cpp (see backprop.hpp for the formulas), as four kernels.
 *
 * One step, all on one stream (so each kernel sees the previous one's output):
 *
 *   copy in        the batch's feature indices ([2][32][n] uint16, the layout
 *                  of nnue::PositionBatch) and targets, from pinned host memory
 *   forward_backward    one block per sample, one thread per accumulator unit
 *                  (256). Forward: thread h sums column h of the active W0
 *                  rows (adjacent threads read adjacent floats: coalesced);
 *                  layer 1 and the output with warp-shuffle dot products.
 *                  Loss and dL/dy. Backward down to dL/dz0. Each sample's
 *                  intermediate vectors (a, h, dz1, dz0, dy) go to global
 *                  memory for the gradient kernels.
 *   dense_gradients     one thread per parameter after W0 (b0, W1, b1, w2,
 *                  b2: 16,705 of them); each sums its gradient over the batch
 *                  in sample order, e.g. gW1[j][i] = sum_b dz1[b][j] a[b][i].
 *   W0 gradient    the sparse part. Ordered (default): the host has sorted the
 *                  batch's (feature, sample) pairs by feature (a counting sort:
 *                  an inverted index); one block per active feature row sums
 *                  dz0 of its samples in sample order. Atomic: every sample
 *                  atomicAdds its dz0 into the rows of its features inside
 *                  forward_backward: no index, but the order of the additions
 *                  depends on scheduling, so the last bits vary run to run.
 *   adam           one thread per parameter; the W1/w2 clamp is fused in.
 *   copy out       the per-sample squared errors; the host sums them in order.
 *
 * Determinism: in Ordered mode every sum has a fixed order (the warp
 * shuffles too), so two runs give the same bytes. The GPU's sums are in a
 * different order than the CPU's, so GPU and CPU agree to rounding, not bit
 * for bit.
 */
#include "nnue/train/cuda/cuda_trainer.hpp"

#include <cuda_runtime.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace chess::nnue::train::cuda {

namespace {

void check(cudaError_t err, const char* what) {
    if (err != cudaSuccess) throw std::runtime_error(std::string("CUDA: ") + what + ": " + cudaGetErrorString(err));
}
#define CHESS_CUDA_CHECK(expr) check((expr), #expr)

constexpr int Threads = Hidden;  // one thread per accumulator unit
constexpr int WarpSize = 32;
constexpr int Warps = Threads / WarpSize;
constexpr std::uint16_t Padding = 0xFFFF;
constexpr int Inputs2 = 2 * Hidden;  // layer 1's input width

// The flat parameter layout of float_network.hpp.
constexpr std::size_t OffW0 = 0;
constexpr std::size_t OffB0 = OffW0 + std::size_t{Inputs} * Hidden;
constexpr std::size_t OffW1 = OffB0 + Hidden;
constexpr std::size_t OffB1 = OffW1 + std::size_t{L1} * Inputs2;
constexpr std::size_t OffW2 = OffB1 + L1;
constexpr std::size_t OffB2 = OffW2 + L1;
constexpr std::size_t Count = OffB2 + 1;
constexpr int DenseCount = static_cast<int>(Count - OffB0);  // everything after W0

__device__ float crelu(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }
__device__ bool linear(float z) { return z > 0.0f && z < 1.0f; }  // crelu' = 1 here, 0 elsewhere
__device__ float sigmoid(float x) { return 1.0f / (1.0f + expf(-x)); }

// Sum over the 32 lanes of a warp, every lane gets the result. The butterfly
// (xor 16, 8, 4, 2, 1) always adds in the same order: deterministic.
__device__ float warp_sum(float v) {
    for (int offset = WarpSize / 2; offset > 0; offset /= 2) v += __shfl_xor_sync(0xFFFFFFFFu, v, offset);
    return v;
}

// Per-sample intermediates, [n][...] each.
struct Scratch {
    float* a;    // [n][512] crelu(z0): layer 1's input
    float* dz0;  // [n][512] dL/dz0
    float* h;    // [n][32]  crelu(z1)
    float* dz1;  // [n][32]  dL/dz1
    float* dy;   // [n]      dL/dy
    float* sse;  // [n]      (sigmoid(y) - sigmoid(t))^2
};

__global__ void forward_backward(const float* __restrict__ params, float* __restrict__ grads,
                                 const std::uint16_t* __restrict__ indices, const float* __restrict__ targets, int n,
                                 Scratch s, bool atomic_w0) {
    __shared__ float z0[Inputs2];
    __shared__ float a[Inputs2];
    __shared__ float z1[L1];
    __shared__ float hid[L1];
    __shared__ float dz1[L1];
    __shared__ float dy_shared;

    const int b = blockIdx.x;
    const int t = threadIdx.x;
    const int warp = t / WarpSize;
    const int lane = t % WarpSize;
    const float* W0 = params + OffW0;
    const float* W1 = params + OffW1;
    const float* w2 = params + OffW2;

    // Feature transformer: z0[p][t] = b0[t] + sum of W0[f][t] over the active f.
    for (int p = 0; p < 2; ++p) {
        float z = params[OffB0 + t];
        for (int k = 0; k < MaxActive; ++k) {
            const std::uint16_t f = indices[(p * MaxActive + k) * n + b];
            if (f == Padding) break;
            z += W0[std::size_t{f} * Hidden + t];
        }
        z0[p * Hidden + t] = z;
        a[p * Hidden + t] = crelu(z);
    }
    __syncthreads();

    // Layer 1: each warp computes 4 of the 32 outputs; lane l takes inputs
    // l, l+32, ... (adjacent lanes read adjacent weights) and warp_sum adds
    // the 32 partial sums.
    for (int j = warp; j < L1; j += Warps) {
        float sum = 0.0f;
        for (int i = lane; i < Inputs2; i += WarpSize) sum += W1[j * Inputs2 + i] * a[i];
        sum = warp_sum(sum);
        if (lane == 0) {
            z1[j] = params[OffB1 + j] + sum;
            hid[j] = crelu(z1[j]);
        }
    }
    __syncthreads();

    // Output, loss and dL/dy (warp 0; L1 == 32 == one value per lane).
    if (warp == 0) {
        const float y = params[OffB2] + warp_sum(w2[lane] * hid[lane]);
        if (lane == 0) {
            const float sy = sigmoid(y);
            const float st = sigmoid(targets[b]);
            const float err = sy - st;
            const float dy = 2.0f * err * sy * (1.0f - sy) * (1.0f / static_cast<float>(n));
            s.sse[b] = err * err;
            s.dy[b] = dy;
            dy_shared = dy;
        }
    }
    __syncthreads();

    // Back through the output layer and h = crelu(z1): dz1 = dy w2 crelu'(z1).
    if (t < L1) {
        const float d = linear(z1[t]) ? dy_shared * w2[t] : 0.0f;
        dz1[t] = d;
        s.dz1[b * L1 + t] = d;
        s.h[b * L1 + t] = hid[t];
    }
    __syncthreads();

    // Back through layer 1 and a = crelu(z0): da = W1^T dz1, dz0 = da crelu'(z0).
    // Thread t does inputs t and t + 256 (one per perspective).
    for (int i = t; i < Inputs2; i += Threads) {
        float da = 0.0f;
        for (int j = 0; j < L1; ++j) da += W1[j * Inputs2 + i] * dz1[j];
        const float d = linear(z0[i]) ? da : 0.0f;
        s.dz0[b * Inputs2 + i] = d;
        s.a[b * Inputs2 + i] = a[i];
        if (atomic_w0) {
            // Atomic mode: add dz0 into the W0 row of every active feature now.
            const int p = i / Hidden;
            for (int k = 0; k < MaxActive; ++k) {
                const std::uint16_t f = indices[(p * MaxActive + k) * n + b];
                if (f == Padding) break;
                if (d != 0.0f) atomicAdd(&grads[OffW0 + std::size_t{f} * Hidden + t], d);
            }
        }
    }
}

// Every parameter after W0, one thread each, summed over the batch in sample order.
__global__ void dense_gradients(float* __restrict__ grads, Scratch s, int n) {
    const int t = blockIdx.x * blockDim.x + threadIdx.x;
    if (t >= DenseCount) return;
    const std::size_t index = OffB0 + static_cast<std::size_t>(t);
    float sum = 0.0f;
    if (index < OffW1) {  // b0: shared by both perspectives, so both halves of dz0
        const int u = static_cast<int>(index - OffB0);
        for (int b = 0; b < n; ++b) sum += s.dz0[b * Inputs2 + u] + s.dz0[b * Inputs2 + Hidden + u];
    } else if (index < OffB1) {  // W1[j][i] += dz1[j] a[i]
        const int e = static_cast<int>(index - OffW1);
        const int j = e / Inputs2, i = e % Inputs2;
        for (int b = 0; b < n; ++b) sum += s.dz1[b * L1 + j] * s.a[b * Inputs2 + i];
    } else if (index < OffW2) {  // b1 += dz1
        const int j = static_cast<int>(index - OffB1);
        for (int b = 0; b < n; ++b) sum += s.dz1[b * L1 + j];
    } else if (index < OffB2) {  // w2 += dy h
        const int j = static_cast<int>(index - OffW2);
        for (int b = 0; b < n; ++b) sum += s.dy[b] * s.h[b * L1 + j];
    } else {  // b2 += dy
        for (int b = 0; b < n; ++b) sum += s.dy[b];
    }
    grads[index] = sum;
}

// Ordered W0 gradient: block r owns feature row rows[r] and sums, in order,
// dz0 of the (sample, perspective) pairs entries[start[r] .. start[r+1]).
// (Cutting the rows of very common features into segments summed by several
// blocks, to balance the work, measured slower on an RTX 3070 Ti.)
__global__ void w0_gradient(float* __restrict__ grads, const float* __restrict__ dz0, const int* __restrict__ rows,
                            const int* __restrict__ start, const int* __restrict__ entries) {
    const int r = blockIdx.x;
    const int t = threadIdx.x;
    const int end = start[r + 1];
    float sum = 0.0f;
    int e = start[r];
    // Four loads in flight before the adds: the loads are independent, the
    // adds stay in entry order (the same result as one at a time).
    for (; e + 4 <= end; e += 4) {
        float v[4];
        for (int u = 0; u < 4; ++u) {
            const int code = entries[e + u];  // sample * 2 + perspective
            v[u] = dz0[(code >> 1) * Inputs2 + (code & 1) * Hidden + t];
        }
        for (int u = 0; u < 4; ++u) sum += v[u];
    }
    for (; e < end; ++e) {
        const int code = entries[e];
        sum += dz0[(code >> 1) * Inputs2 + (code & 1) * Hidden + t];
    }
    grads[OffW0 + std::size_t(rows[r]) * Hidden + t] = sum;
}

// Adam (adam.hpp), then the clamp of W1 and w2 to +-127/64.
__global__ void adam_step(float* __restrict__ params, const float* __restrict__ grads, float* __restrict__ m,
                          float* __restrict__ v, AdamSettings o, float correction1, float correction2) {
    const std::size_t i = std::size_t(blockIdx.x) * blockDim.x + threadIdx.x;
    if (i >= Count) return;
    const float g = grads[i];
    const float mi = o.beta1 * m[i] + (1.0f - o.beta1) * g;
    const float vi = o.beta2 * v[i] + (1.0f - o.beta2) * g * g;
    m[i] = mi;
    v[i] = vi;
    float p = params[i] - o.lr * (mi / correction1) / (sqrtf(vi / correction2) + o.eps);
    if ((i >= OffW1 && i < OffB1) || (i >= OffW2 && i < OffB2)) {
        const float limit = 127.0f / QB;
        p = fminf(fmaxf(p, -limit), limit);
    }
    params[i] = p;
}

template <class T>
T* device_alloc(std::size_t n) {
    T* p = nullptr;
    CHESS_CUDA_CHECK(cudaMalloc(&p, n * sizeof(T)));
    return p;
}
template <class T>
T* host_alloc(std::size_t n) {
    T* p = nullptr;
    CHESS_CUDA_CHECK(cudaMallocHost(&p, n * sizeof(T)));
    return p;
}

}  // namespace

bool device_available() {
    int n = 0;
    return cudaGetDeviceCount(&n) == cudaSuccess && n > 0;
}

std::string device_description() {
    if (!device_available()) return "no CUDA device";
    cudaDeviceProp prop{};
    if (cudaGetDeviceProperties(&prop, 0) != cudaSuccess) return "unknown CUDA device";
    std::size_t free = 0, total = 0;
    cudaMemGetInfo(&free, &total);
    char text[256];
    std::snprintf(text, sizeof text, "%s, compute %d.%d, %.1f of %.1f GB free", prop.name, prop.major, prop.minor,
                  static_cast<double>(free) / 1e9, static_cast<double>(total) / 1e9);
    return text;
}

struct Trainer::Impl {
    AdamSettings adam;
    Reduction reduction;
    int max_batch = 0;
    long long t = 0;  // Adam steps taken
    cudaStream_t stream = nullptr;

    // Device.
    float* params = nullptr;
    float* grads = nullptr;
    float* m = nullptr;
    float* v = nullptr;
    Scratch scratch{};
    std::uint16_t* indices = nullptr;
    float* targets = nullptr;
    // The inverted index (ordered mode), one allocation:
    int* rows = nullptr;     // [Inputs] the batch's active feature rows
    int* start = nullptr;    // [Inputs + 1] where each row's entries begin
    int* entries = nullptr;  // sample * 2 + perspective, grouped by row, in sample order

    // Pinned host staging (asynchronous copies need page-locked memory).
    std::uint16_t* host_indices = nullptr;
    float* host_targets = nullptr;
    int* host_index = nullptr;  // rows | start | entries: one buffer, one copy
    float* host_sse = nullptr;

    ~Impl() {
        // No exceptions from a destructor: ignore errors while freeing.
        if (stream) cudaStreamSynchronize(stream);
        for (void* p : {static_cast<void*>(params), static_cast<void*>(grads), static_cast<void*>(m),
                        static_cast<void*>(v), static_cast<void*>(scratch.a), static_cast<void*>(scratch.dz0),
                        static_cast<void*>(scratch.h), static_cast<void*>(scratch.dz1), static_cast<void*>(scratch.dy),
                        static_cast<void*>(scratch.sse), static_cast<void*>(indices), static_cast<void*>(targets),
                        static_cast<void*>(rows)})
            cudaFree(p);
        cudaFreeHost(host_indices);
        cudaFreeHost(host_targets);
        cudaFreeHost(host_index);
        cudaFreeHost(host_sse);
        if (stream) cudaStreamDestroy(stream);
    }
};

namespace {
// Upper bound of (feature, sample, perspective) pairs in a batch.
std::size_t max_entries(int max_batch) { return std::size_t(max_batch) * 2 * MaxActive; }
// rows + start + entries.
std::size_t index_ints(int max_batch) { return 2 * std::size_t{Inputs} + 1 + max_entries(max_batch); }
}  // namespace

Trainer::Trainer(const float* params, std::size_t count, AdamSettings adam, int max_batch, Reduction reduction)
    : impl_(std::make_unique<Impl>()) {
    if (count != Count) throw std::invalid_argument("cuda::Trainer: wrong parameter count");
    if (max_batch < 1) throw std::invalid_argument("cuda::Trainer: max_batch must be positive");
    Impl& d = *impl_;
    d.adam = adam;
    d.reduction = reduction;
    d.max_batch = max_batch;

    // Check the memory first: a clear message beats a failed cudaMalloc
    // halfway through (another program, e.g. a language model, may hold most
    // of the GPU).
    const std::size_t nb = static_cast<std::size_t>(max_batch);
    const std::size_t floats = 4 * Count + nb * (2 * Inputs2 + 2 * L1 + 3);
    const std::size_t needed = floats * sizeof(float) + nb * 2 * MaxActive * sizeof(std::uint16_t) +
                               index_ints(max_batch) * sizeof(int);
    std::size_t free = 0, total = 0;
    CHESS_CUDA_CHECK(cudaMemGetInfo(&free, &total));
    if (needed + (64u << 20) > free) {  // + 64 MB for the context and kernels
        char text[256];
        std::snprintf(text, sizeof text,
                      "CUDA: the trainer needs about %.0f MB of GPU memory, only %.0f of %.0f MB are free "
                      "(other programs are using the GPU); try a smaller --batch or --device cpu",
                      static_cast<double>(needed + (64u << 20)) / 1e6, static_cast<double>(free) / 1e6,
                      static_cast<double>(total) / 1e6);
        throw std::runtime_error(text);
    }

    CHESS_CUDA_CHECK(cudaStreamCreateWithFlags(&d.stream, cudaStreamNonBlocking));
    d.params = device_alloc<float>(Count);
    d.grads = device_alloc<float>(Count);
    d.m = device_alloc<float>(Count);
    d.v = device_alloc<float>(Count);
    CHESS_CUDA_CHECK(cudaMemcpy(d.params, params, Count * sizeof(float), cudaMemcpyHostToDevice));
    CHESS_CUDA_CHECK(cudaMemset(d.grads, 0, Count * sizeof(float)));
    CHESS_CUDA_CHECK(cudaMemset(d.m, 0, Count * sizeof(float)));
    CHESS_CUDA_CHECK(cudaMemset(d.v, 0, Count * sizeof(float)));
    d.scratch.a = device_alloc<float>(nb * Inputs2);
    d.scratch.dz0 = device_alloc<float>(nb * Inputs2);
    d.scratch.h = device_alloc<float>(nb * L1);
    d.scratch.dz1 = device_alloc<float>(nb * L1);
    d.scratch.dy = device_alloc<float>(nb);
    d.scratch.sse = device_alloc<float>(nb);
    d.indices = device_alloc<std::uint16_t>(nb * 2 * MaxActive);
    d.targets = device_alloc<float>(nb);
    d.rows = device_alloc<int>(index_ints(max_batch));
    d.start = d.rows + Inputs;
    d.entries = d.start + Inputs + 1;
    d.host_indices = host_alloc<std::uint16_t>(nb * 2 * MaxActive);
    d.host_targets = host_alloc<float>(nb);
    d.host_index = host_alloc<int>(index_ints(max_batch));
    d.host_sse = host_alloc<float>(nb);
}

Trainer::~Trainer() = default;

double Trainer::step(const std::uint16_t* indices, const float* targets, int n) {
    Impl& d = *impl_;
    if (n < 1 || n > d.max_batch) throw std::invalid_argument("cuda::Trainer::step: batch size out of range");
    const std::size_t nb = static_cast<std::size_t>(n);
    std::memcpy(d.host_indices, indices, nb * 2 * MaxActive * sizeof(std::uint16_t));
    std::memcpy(d.host_targets, targets, nb * sizeof(float));
    CHESS_CUDA_CHECK(cudaMemcpyAsync(d.indices, d.host_indices, nb * 2 * MaxActive * sizeof(std::uint16_t),
                                        cudaMemcpyHostToDevice, d.stream));
    CHESS_CUDA_CHECK(cudaMemcpyAsync(d.targets, d.host_targets, nb * sizeof(float), cudaMemcpyHostToDevice, d.stream));

    // Ordered mode: the inverted index, by counting sort. Pass 1 counts the
    // samples of each feature; a prefix sum turns counts into start offsets;
    // pass 2 drops each (sample, perspective) into its feature's slot, in
    // sample order. Only the rows that occur get a block.
    int active_rows = 0;
    if (d.reduction == Reduction::Ordered) {
        std::array<int, Inputs> count{};
        for (int p = 0; p < 2; ++p)
            for (int k = 0; k < MaxActive; ++k)
                for (int b = 0; b < n; ++b) {
                    const std::uint16_t f = indices[(std::size_t(p) * MaxActive + k) * nb + b];
                    if (f != Padding) ++count[f];
                }
        int* rows = d.host_index;
        int* start = rows + Inputs;
        int* entries = start + Inputs + 1;
        std::array<int, Inputs> slot{};  // next free entry of each feature
        int total = 0;
        for (int f = 0; f < Inputs; ++f) {
            if (count[f] == 0) continue;
            rows[active_rows] = f;
            start[active_rows] = total;
            slot[f] = total;
            total += count[f];
            ++active_rows;
        }
        start[active_rows] = total;
        for (int b = 0; b < n; ++b)
            for (int p = 0; p < 2; ++p)
                for (int k = 0; k < MaxActive; ++k) {
                    const std::uint16_t f = indices[(std::size_t(p) * MaxActive + k) * nb + b];
                    if (f == Padding) break;
                    entries[slot[f]++] = b * 2 + p;
                }
        const std::size_t used = static_cast<std::size_t>(entries - d.host_index) + std::size_t(total);
        CHESS_CUDA_CHECK(cudaMemcpyAsync(d.rows, d.host_index, used * sizeof(int), cudaMemcpyHostToDevice, d.stream));
    }

    // Only W0 needs clearing: dense_gradients overwrites every other gradient.
    CHESS_CUDA_CHECK(cudaMemsetAsync(d.grads, 0, std::size_t{Inputs} * Hidden * sizeof(float), d.stream));
    forward_backward<<<static_cast<unsigned>(n), Threads, 0, d.stream>>>(d.params, d.grads, d.indices, d.targets, n,
                                                                         d.scratch, d.reduction == Reduction::Atomic);
    CHESS_CUDA_CHECK(cudaGetLastError());
    dense_gradients<<<(DenseCount + 255) / 256, 256, 0, d.stream>>>(d.grads, d.scratch, n);
    CHESS_CUDA_CHECK(cudaGetLastError());
    if (d.reduction == Reduction::Ordered && active_rows > 0) {
        w0_gradient<<<static_cast<unsigned>(active_rows), Threads, 0, d.stream>>>(d.grads, d.scratch.dz0, d.rows,
                                                                                 d.start, d.entries);
        CHESS_CUDA_CHECK(cudaGetLastError());
    }
    // Bias corrections in double on the host, exactly as Adam::begin_step does.
    ++d.t;
    const auto c1 = static_cast<float>(1.0 - std::pow(static_cast<double>(d.adam.beta1), static_cast<double>(d.t)));
    const auto c2 = static_cast<float>(1.0 - std::pow(static_cast<double>(d.adam.beta2), static_cast<double>(d.t)));
    adam_step<<<static_cast<unsigned>((Count + 255) / 256), 256, 0, d.stream>>>(d.params, d.grads, d.m, d.v, d.adam, c1, c2);
    CHESS_CUDA_CHECK(cudaGetLastError());

    CHESS_CUDA_CHECK(cudaMemcpyAsync(d.host_sse, d.scratch.sse, nb * sizeof(float), cudaMemcpyDeviceToHost, d.stream));
    CHESS_CUDA_CHECK(cudaStreamSynchronize(d.stream));
    double sse = 0;
    for (int b = 0; b < n; ++b) sse += d.host_sse[b];
    return sse / static_cast<double>(n);
}

void Trainer::download(float* params) const {
    CHESS_CUDA_CHECK(cudaStreamSynchronize(impl_->stream));
    CHESS_CUDA_CHECK(cudaMemcpy(params, impl_->params, Count * sizeof(float), cudaMemcpyDeviceToHost));
}

void Trainer::download_gradient(float* grads) const {
    CHESS_CUDA_CHECK(cudaStreamSynchronize(impl_->stream));
    CHESS_CUDA_CHECK(cudaMemcpy(grads, impl_->grads, Count * sizeof(float), cudaMemcpyDeviceToHost));
}

}  // namespace chess::nnue::train::cuda
