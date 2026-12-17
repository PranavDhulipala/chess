/**
 * @file kernels_scalar.cpp
 * @brief The scalar (portable) NNUE kernels: the reference every other
 *        backend must match bit for bit.
 *
 * Plain loops over integers; the compiler may still auto-vectorize them
 * (-fopt-info-vec or /Qvec-report:2 show which loops did).
 */
#include <cstddef>

#include "nnue/layout.hpp"

namespace chess::nnue::detail {

namespace {
// The same clamp is in batch.cpp. Not shared through
// layout.hpp on purpose: kernels_avx2.cpp would compile an inline copy with
// AVX2 flags too, and the linker might keep that one (see layout.hpp).
constexpr int clipped_relu(int x) { return x < 0 ? 0 : (x > QA ? QA : x); }
}  // namespace

void update_scalar(const std::int16_t* src, std::int16_t* dst, const std::int16_t* ft_weights,
                   const std::uint16_t* added, int n_added, const std::uint16_t* removed, int n_removed) {
    for (int h = 0; h < Hidden; ++h) dst[h] = src[h];
    for (int i = 0; i < n_added; ++i) {
        const std::int16_t* row = ft_weights + static_cast<std::ptrdiff_t>(added[i]) * Hidden;
        for (int h = 0; h < Hidden; ++h) dst[h] = static_cast<std::int16_t>(dst[h] + row[h]);
    }
    for (int i = 0; i < n_removed; ++i) {
        const std::int16_t* row = ft_weights + static_cast<std::ptrdiff_t>(removed[i]) * Hidden;
        for (int h = 0; h < Hidden; ++h) dst[h] = static_cast<std::int16_t>(dst[h] - row[h]);
    }
}

std::int32_t propagate_scalar(const NetworkView& net, const std::int16_t* stm, const std::int16_t* nstm) {
    // Layer 1 input: the side to move's accumulator first, then the other side's.
    std::uint8_t input[2 * Hidden];
    for (int h = 0; h < Hidden; ++h) {
        input[h] = static_cast<std::uint8_t>(clipped_relu(stm[h]));
        input[Hidden + h] = static_cast<std::uint8_t>(clipped_relu(nstm[h]));
    }
    std::int32_t output = net.out_bias;
    for (std::ptrdiff_t j = 0; j < L1; ++j) {
        const std::int8_t* row = net.l1_weights + j * 2 * Hidden;
        std::int32_t sum = net.l1_bias[j];
        for (int i = 0; i < 2 * Hidden; ++i) sum += input[i] * row[i];
        output += clipped_relu(sum >> QBShift) * net.out_weights[j];
    }
    return output;
}

}  // namespace chess::nnue::detail
