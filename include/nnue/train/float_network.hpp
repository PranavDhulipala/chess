/**
 * @file float_network.hpp
 * @brief The network being trained: the float twin of nnue::Network
 *        (768 -> 2x256 -> 32 -> 1), all parameters in one flat vector.
 *
 * One flat vector (instead of six arrays) because everything that touches
 * "all parameters" becomes one loop: Adam, zeroing a gradient, summing the
 * per-thread gradients, the GPU copy. The tensors are slices of it, in this
 * order (the same order as the weights file):
 *
 *   W0 [768][256]  feature transformer, feature-major (row f = the weights of
 *                  feature f), exactly like Network::ft_weights
 *   b0 [256]       feature transformer bias (shared by both perspectives)
 *   W1 [32][512]   layer 1, row-major; inputs 0..255 are the side to move's
 *                  accumulator, 256..511 the other side's
 *   b1 [32]
 *   w2 [32]        output layer
 *   b2 [1]
 *
 * A gradient has exactly the same layout, so it is a std::vector<Real> of
 * ParameterCount elements and Tensors[] tells where each tensor starts.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "nnue/layout.hpp"

namespace chess::nnue::train {

/**
 * @brief The six parameter tensors.
 */
enum class Tensor { W0, b0, W1, b1, w2, b2 };

/**
 * @brief Where a tensor lives in the flat parameter vector.
 */
struct TensorInfo {
    Tensor tensor;          // which one
    std::string_view name;  // "W0", "b0", ...
    std::size_t offset;     // first element
    std::size_t size;       // element count
};

/** @brief The tensor table, in storage order. */
inline constexpr std::array<TensorInfo, 6> Tensors{{
    {Tensor::W0, "W0", 0, std::size_t{Inputs} * Hidden},
    {Tensor::b0, "b0", std::size_t{Inputs} * Hidden, Hidden},
    {Tensor::W1, "W1", std::size_t{Inputs} * Hidden + Hidden, std::size_t{L1} * 2 * Hidden},
    {Tensor::b1, "b1", std::size_t{Inputs} * Hidden + Hidden + std::size_t{L1} * 2 * Hidden, L1},
    {Tensor::w2, "w2", std::size_t{Inputs} * Hidden + Hidden + std::size_t{L1} * 2 * Hidden + L1, L1},
    {Tensor::b2, "b2", std::size_t{Inputs} * Hidden + Hidden + std::size_t{L1} * 2 * Hidden + std::size_t{2} * L1, 1},
}};

/** @brief Total number of parameters: 196,608 + 256 + 16,384 + 32 + 32 + 1 = 213,313. */
inline constexpr std::size_t ParameterCount = Tensors[5].offset + Tensors[5].size;
static_assert(ParameterCount == 213313);

/**
 * @brief The tensor table entry of one tensor.
 * @param t The tensor.
 * @return Its offset, size and name.
 */
constexpr const TensorInfo& info(Tensor t) { return Tensors[static_cast<std::size_t>(t)]; }

/** @brief Largest |weight| of W1 and w2 that still fits int8 after scaling by QB: 127/64. */
inline constexpr double QuantizedWeightLimit = 127.0 / QB;

/**
 * @brief The float network. Real is float for training and double for the
 *        gradient check.
 */
template <class Real>
struct FloatNetwork {
    /** @brief All parameters, laid out as in Tensors. */
    std::vector<Real> params = std::vector<Real>(ParameterCount, Real(0));

    /**
     * @brief One tensor as a slice of params.
     * @param t The tensor.
     * @return Its elements.
     */
    std::span<Real> tensor(Tensor t) { return std::span<Real>(params).subspan(info(t).offset, info(t).size); }

    /**
     * @brief One tensor as a read-only slice of params.
     * @param t The tensor.
     * @return Its elements.
     */
    std::span<const Real> tensor(Tensor t) const {
        return std::span<const Real>(params).subspan(info(t).offset, info(t).size);
    }

    /**
     * @brief Pointer to the first element of a tensor (for the hot loops).
     * @param t The tensor.
     * @return The pointer.
     */
    const Real* data(Tensor t) const { return params.data() + info(t).offset; }

    /**
     * @brief Mutable pointer to the first element of a tensor.
     * @param t The tensor.
     * @return The pointer.
     */
    Real* data(Tensor t) { return params.data() + info(t).offset; }

    /**
     * @brief Bit-for-bit equality of all parameters.
     * @return True if every parameter is equal.
     */
    bool operator==(const FloatNetwork&) const = default;
};

/**
 * @brief The recipe's initial weights, drawn from a seeded splitmix64 stream:
 *        W0 ~ N(0, 0.05), b0 = 0.3, W1 ~ N(0, 1/sqrt(512)), b1 = 0,
 *        w2 ~ N(0, 1/sqrt(32)), b2 = 0.
 * @param seed The random seed.
 * @return The network.
 * @note Why these numbers: a position has ~25 pieces, so an accumulator is
 *       0.3 + a sum of ~25 N(0, 0.05) draws, about N(0.3, 0.25): most units
 *       start inside the clipped ReLU's linear range (0, 1), where the
 *       gradient flows. 1/sqrt(fan_in) for the dense layers keeps their
 *       outputs at a similar scale to their inputs.
 */
template <class Real>
FloatNetwork<Real> initial_network(std::uint64_t seed);

/**
 * @brief Clamps W1 and w2 to +-127/64 so that round(w * 64) fits in int8.
 *        Called after every optimizer step. W0 is not clamped: it is stored
 *        as int16 (+-258 after scaling by 127), far beyond what training reaches.
 * @param net The network, changed in place.
 */
template <class Real>
void clamp_for_quantization(FloatNetwork<Real>& net);

/**
 * @brief The same network in another precision (float <-> double).
 * @param net The network.
 * @return The converted copy.
 */
template <class To, class From>
FloatNetwork<To> convert(const FloatNetwork<From>& net) {
    FloatNetwork<To> out;
    for (std::size_t i = 0; i < ParameterCount; ++i) out.params[i] = static_cast<To>(net.params[i]);
    return out;
}

}  // namespace chess::nnue::train
