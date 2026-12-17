/**
 * @file batch.cpp
 * @brief PositionBatch, and batched CPU evaluation as matrix products over the SoA layout.
 */
#include "nnue/batch.hpp"

#include <algorithm>
#include <stdexcept>

#include "nnue/features.hpp"

namespace chess::nnue {

PositionBatch::PositionBatch(std::size_t capacity)
    : capacity_(capacity), indices_(std::size_t{2} * MaxActive * capacity, Padding) {
    if (capacity == 0) throw std::invalid_argument("PositionBatch: capacity must be > 0");
}

void PositionBatch::clear() {
    std::fill(indices_.begin(), indices_.end(), Padding);
    size_ = 0;
    max_active_ = 0;
}

void PositionBatch::add(const Position& pos) {
    if (full()) throw std::length_error("PositionBatch is full");
    const Color stm = pos.side_to_move();
    for (int p = 0; p < 2; ++p) {
        const FeatureList f = active_features(pos, p == 0 ? stm : ~stm);
        for (int k = 0; k < f.size; ++k)
            indices_[(static_cast<std::size_t>(p) * MaxActive + static_cast<std::size_t>(k)) * capacity_ + size_] =
                f.indices[static_cast<std::size_t>(k)];
        max_active_ = std::max(max_active_, f.size);
    }
    ++size_;
}

namespace {
// The same clamp is in kernels_scalar.cpp. Not shared through
// layout.hpp on purpose: kernels_avx2.cpp would compile an inline copy with
// AVX2 flags too, and the linker might keep that one (see layout.hpp).
constexpr int clipped_relu(int x) { return std::clamp(x, 0, QA); }
}  // namespace

void evaluate_batch_cpu(const Network& net, const PositionBatch& batch, std::span<std::int32_t> out) {
    const std::size_t n = batch.size();
    if (out.size() < n) throw std::invalid_argument("evaluate_batch_cpu: output span too small");
    if (n == 0) return;

    // 1. Feature transformer, one position at a time (sparse: a gather of
    //    ~32 rows), then the clipped activations are written transposed into
    //    the SoA matrix act[i][b], i = 0..511 (stm accumulator, then other).
    std::vector<std::uint8_t> act(std::size_t{2} * Hidden * n);
    std::int16_t acc[Hidden];
    for (std::size_t b = 0; b < n; ++b) {
        for (int p = 0; p < 2; ++p) {
            std::copy(net.ft_bias.begin(), net.ft_bias.end(), acc);
            for (int k = 0; k < batch.max_active(); ++k) {
                const std::uint16_t idx = batch.slot(p, k)[b];
                if (idx == PositionBatch::Padding) continue;
                const std::int16_t* row = net.ft_weights.data() + static_cast<std::size_t>(idx) * Hidden;
                for (int h = 0; h < Hidden; ++h) acc[h] = static_cast<std::int16_t>(acc[h] + row[h]);
            }
            for (int h = 0; h < Hidden; ++h)
                act[(static_cast<std::size_t>(p) * Hidden + static_cast<std::size_t>(h)) * n + b] =
                    static_cast<std::uint8_t>(clipped_relu(acc[h]));
        }
    }

    // 2. Layer 1 and the output layer as a matrix product over the batch.
    std::fill_n(out.begin(), n, net.out_bias);
    std::vector<std::int32_t> sum(n);
    for (int j = 0; j < L1; ++j) {
        std::fill(sum.begin(), sum.end(), net.l1_bias[static_cast<std::size_t>(j)]);
        const std::int8_t* row = net.l1_weights.data() + static_cast<std::size_t>(j) * 2 * Hidden;
        for (int i = 0; i < 2 * Hidden; ++i) {
            const std::int32_t w = row[i];
            const std::uint8_t* a = act.data() + static_cast<std::size_t>(i) * n;
            for (std::size_t b = 0; b < n; ++b) sum[b] += w * a[b];  // contiguous in b: vectorizes
        }
        // An int8 weight; clang-tidy sees only signed char here.
        const std::int32_t w_out = net.out_weights[static_cast<std::size_t>(j)];  // NOLINT(bugprone-signed-char-misuse)
        for (std::size_t b = 0; b < n; ++b) out[b] += clipped_relu(sum[b] >> QBShift) * w_out;
    }
}

std::vector<std::int32_t> evaluate_batch_cpu(const Network& net, const PositionBatch& batch) {
    std::vector<std::int32_t> out(batch.size());
    evaluate_batch_cpu(net, batch, out);
    return out;
}

}  // namespace chess::nnue
