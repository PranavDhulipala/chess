/**
 * @file quantize.hpp
 * @brief Float network -> the integer nnue::Network the engine loads.
 *
 * The engine computes in integers (layout.hpp). A float activation in [0, 1]
 * becomes 0..QA (QA = 127); a layer-1 or output weight w becomes round(w * QB)
 * (QB = 64). Each tensor's scale follows from what it is added to:
 *
 *   ft_bias, ft_weights   x QA        int16   the accumulator is an activation (x QA)
 *   l1_weights            x QB        int8    multiplies an activation (x QA):
 *   l1_bias               x QA*QB     int32     the products carry QA*QB, so does the bias
 *   (then the kernel shifts right by 6 = divides by QB: back to x QA)
 *   out_weights           x QB        int8    the same again for the output layer
 *   out_bias              x QA*QB     int32
 *
 * The raw output therefore carries QA*QB, and centipawns are
 * raw * OutputScale / (QA * QB).
 *
 * Rounding is half to even (std::nearbyint in the default rounding mode),
 * then a clamp to the integer type. W1 and w2 were clamped to +-127/64
 * during training, so they never saturate.
 */
#pragma once

#include <cstdint>
#include <memory>
#include <span>

#include "nnue/network.hpp"
#include "nnue/train/float_network.hpp"
#include "nnue/train/sample.hpp"

namespace chess::nnue::train {

/**
 * @brief Scales, rounds half to even, and clamps one value.
 * @param x The float value.
 * @param scale The scale (QA, QB or QA*QB).
 * @param lo The integer type's minimum.
 * @param hi The integer type's maximum.
 * @return clamp(nearbyint(x * scale), lo, hi).
 */
std::int64_t quantize_value(float x, int scale, std::int64_t lo, std::int64_t hi);

/**
 * @brief The integer network for a float network (scales in the file comment).
 * @param net The trained network.
 * @return The quantized network, ready for nnue::serialize / save_network.
 */
std::unique_ptr<Network> quantize(const FloatNetwork<float>& net);

/**
 * @brief The largest |accumulator| the quantized network reaches on these
 *        samples, computed in int32. The inference kernels add in int16 and
 *        wrap silently above 32767, so a result above that means the
 *        exported network computes garbage on such positions.
 * @param net The quantized network.
 * @param samples Positions to check.
 * @return max over samples, perspectives and units of |ft_bias + sum of rows|.
 */
std::int32_t max_accumulator(const Network& net, std::span<const Sample> samples);

}  // namespace chess::nnue::train
