#pragma once
// The shape of the network and the low-level kernels (track 10).
//
// This header is deliberately tiny: it includes only <cstdint> and declares
// plain functions over raw pointers. kernels_avx2.cpp is compiled with
// /arch:AVX2 (-mavx2) and includes nothing but this header and <immintrin.h>.
// Why: every inline function a translation unit instantiates (std::array's
// operator[], std::vector's size(), ...) is emitted in that object file too,
// compiled with *its* flags. The linker keeps one copy of each inline
// function, chosen arbitrarily: if it keeps the AVX2 copy, the "scalar" code
// path crashes on a CPU without AVX2 (illegal instruction). Keeping the AVX2
// translation unit free of shared inline code avoids that ODR trap.
//
// The network ("768 -> 2x256 -> 32 -> 1"):
//
//   input      768 features per perspective: (own/their piece, type, square)
//   feature    a 768x256 int16 matrix; its output (the accumulator) is kept
//   transformer up to date incrementally as moves are made and unmade
//   layer 1    clipped ReLU of [stm accumulator, other accumulator] (512 x uint8)
//              times a 32x512 int8 matrix -> int32, >> 6, clipped ReLU
//   output     32 x int8 -> one int32, scaled to centipawns
//
// Quantization: a float activation in [0, 1] is stored as 0..QA (127). Layer
// weights w are stored as round(w * QB) (QB = 64), so a dot product of
// activations and weights carries a factor QA*QB; ">> 6" divides QB out.

#include <cstdint>

namespace chess::nnue {

inline constexpr int Inputs = 768;  // 2 colors x 6 piece types x 64 squares
inline constexpr int Hidden = 256;  // accumulator size, per perspective
inline constexpr int L1 = 32;       // hidden layer
inline constexpr int QA = 127;      // activation scale (clipped ReLU range 0..QA)
inline constexpr int QB = 64;       // weight scale of layer 1 and the output layer
inline constexpr int QBShift = 6;   // log2(QB)
inline constexpr int OutputScale = 400;  // network output 1.0 == 400 centipawns
inline constexpr int MaxActive = 32;     // at most 32 pieces on the board

static_assert((1 << QBShift) == QB);
static_assert(Hidden % 16 == 0, "the AVX2 kernels process 16 int16 per register");

// Non-owning view of a Network's arrays (see network.hpp for the layout).
struct NetworkView {
    const std::int16_t* ft_bias;     // [Hidden]
    const std::int16_t* ft_weights;  // [Inputs][Hidden], feature-major: one row per feature
    const std::int32_t* l1_bias;     // [L1]
    const std::int8_t* l1_weights;   // [L1][2 * Hidden], row-major
    const std::int8_t* out_weights;  // [L1]
    std::int32_t out_bias;
};

// dst = src + sum of the rows `added` - sum of the rows `removed` of ft_weights.
// dst may equal src (in-place update). Arithmetic wraps modulo 2^16, exactly
// like the SIMD instructions do.
using UpdateFn = void (*)(const std::int16_t* src, std::int16_t* dst, const std::int16_t* ft_weights,
                          const std::uint16_t* added, int n_added, const std::uint16_t* removed, int n_removed);
// The rest of the network: accumulators of the side to move and of the other
// side -> the raw int32 output (multiply by OutputScale / (QA * QB) for cp).
using PropagateFn = std::int32_t (*)(const NetworkView& net, const std::int16_t* stm, const std::int16_t* nstm);

struct Kernels {
    const char* name;
    UpdateFn update;
    PropagateFn propagate;
};

namespace detail {
void update_scalar(const std::int16_t* src, std::int16_t* dst, const std::int16_t* ft_weights,
                   const std::uint16_t* added, int n_added, const std::uint16_t* removed, int n_removed);
std::int32_t propagate_scalar(const NetworkView& net, const std::int16_t* stm, const std::int16_t* nstm);

#if defined(CHESSCPP_NNUE_HAS_AVX2)
void update_avx2(const std::int16_t* src, std::int16_t* dst, const std::int16_t* ft_weights,
                 const std::uint16_t* added, int n_added, const std::uint16_t* removed, int n_removed);
std::int32_t propagate_avx2(const NetworkView& net, const std::int16_t* stm, const std::int16_t* nstm);
#endif
}  // namespace detail

}  // namespace chess::nnue
