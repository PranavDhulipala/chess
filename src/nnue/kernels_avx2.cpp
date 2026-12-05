// The AVX2 NNUE kernels (track 10A). This file alone is compiled with
// /arch:AVX2 (MSVC) or -mavx2 (GCC/Clang); the rest of the program runs on
// any x86-64 CPU and calls in here only after the CPU said it has AVX2
// (see cpu.cpp and Evaluator). Don't include any standard header here
// (see the comment at the top of layout.hpp).
//
// The results must equal the scalar kernels exactly: every operation below is
// the integer operation the scalar code does, just 16 or 32 lanes at a time.

#include <immintrin.h>

#include "nnue/layout.hpp"

namespace chess::nnue::detail {

namespace {

constexpr int Chunks16 = Hidden / 16;  // __m256i registers per accumulator (16 x int16 each)

inline __m256i load(const void* p) { return _mm256_loadu_si256(static_cast<const __m256i*>(p)); }
inline void store(void* p, __m256i v) { _mm256_storeu_si256(static_cast<__m256i*>(p), v); }

// Sum of the 8 int32 lanes.
inline int horizontal_sum(__m256i v) {
    __m128i s = _mm_add_epi32(_mm256_castsi256_si128(v), _mm256_extracti128_si256(v, 1));
    s = _mm_add_epi32(s, _mm_shuffle_epi32(s, 0x4E));  // swap 64-bit halves
    s = _mm_add_epi32(s, _mm_shuffle_epi32(s, 0xB1));  // swap 32-bit pairs
    return _mm_cvtsi128_si32(s);
}

}  // namespace

void update_avx2(const std::int16_t* src, std::int16_t* dst, const std::int16_t* ft_weights,
                 const std::uint16_t* added, int n_added, const std::uint16_t* removed, int n_removed) {
    // BEGIN SOLUTION(track10): AVX2 accumulator update: keep all 16 registers of the accumulator live, add/subtract whole rows with _mm256_add_epi16/_mm256_sub_epi16.
    // Register blocking: 256 int16 = 16 YMM registers, exactly what x86-64
    // has. Load the accumulator once, stream every changed row through it,
    // store once (instead of a load/store per row).
    __m256i acc[Chunks16];
    for (int c = 0; c < Chunks16; ++c) acc[c] = load(src + 16 * c);
    for (int i = 0; i < n_added; ++i) {
        const std::int16_t* row = ft_weights + static_cast<long long>(added[i]) * Hidden;
        for (int c = 0; c < Chunks16; ++c) acc[c] = _mm256_add_epi16(acc[c], load(row + 16 * c));
    }
    for (int i = 0; i < n_removed; ++i) {
        const std::int16_t* row = ft_weights + static_cast<long long>(removed[i]) * Hidden;
        for (int c = 0; c < Chunks16; ++c) acc[c] = _mm256_sub_epi16(acc[c], load(row + 16 * c));
    }
    for (int c = 0; c < Chunks16; ++c) store(dst + 16 * c, acc[c]);
    // STUB update_scalar(src, dst, ft_weights, added, n_added, removed, n_removed);
    // END SOLUTION
}

std::int32_t propagate_avx2(const NetworkView& net, const std::int16_t* stm, const std::int16_t* nstm) {
    alignas(32) std::uint8_t input[2 * Hidden];

    // BEGIN SOLUTION(track10): Clipped ReLU with AVX2: clamp int16 to 0..QA, pack two registers to 32 x uint8, fix the lane order.
    const __m256i zero = _mm256_setzero_si256();
    const __m256i qa = _mm256_set1_epi16(QA);
    const std::int16_t* sides[2] = {stm, nstm};
    for (int side = 0; side < 2; ++side) {
        for (int c = 0; c < Hidden / 32; ++c) {
            const __m256i a = _mm256_min_epi16(_mm256_max_epi16(load(sides[side] + 32 * c), zero), qa);
            const __m256i b = _mm256_min_epi16(_mm256_max_epi16(load(sides[side] + 32 * c + 16), zero), qa);
            // packus works per 128-bit lane: [a0..7 b0..7 | a8..15 b8..15].
            // Swap the middle 64-bit blocks to get [a0..15 b0..15].
            const __m256i packed = _mm256_permute4x64_epi64(_mm256_packus_epi16(a, b), 0xD8);
            store(input + side * Hidden + 32 * c, packed);
        }
    }
    // STUB for (auto& x : input) x = 0;
    // END SOLUTION

    // BEGIN SOLUTION(track10): Layer 1 dot products with _mm256_maddubs_epi16 (u8 x i8 -> i16 pairs) and _mm256_madd_epi16 (-> i32).
    // maddubs adds two u8*i8 products into a *saturating* int16. With inputs
    // in 0..127 and weights in -128..127 the worst case is 2*127*128 = 32512,
    // so it never saturates and the result is exact.
    const __m256i ones = _mm256_set1_epi16(1);
    std::int32_t output = net.out_bias;
    for (int j = 0; j < L1; ++j) {
        const std::int8_t* row = net.l1_weights + j * 2 * Hidden;
        __m256i sum = _mm256_setzero_si256();
        for (int c = 0; c < 2 * Hidden / 32; ++c) {
            const __m256i pairs = _mm256_maddubs_epi16(load(input + 32 * c), load(row + 32 * c));
            sum = _mm256_add_epi32(sum, _mm256_madd_epi16(pairs, ones));
        }
        int h = (net.l1_bias[j] + horizontal_sum(sum)) >> QBShift;
        h = h < 0 ? 0 : (h > QA ? QA : h);
        output += h * net.out_weights[j];
    }
    return output;
    // STUB (void)input;
    // STUB return propagate_scalar(net, stm, nstm);
    // END SOLUTION
}

}  // namespace chess::nnue::detail
