/**
 * @file backprop.hpp
 * @brief The float forward pass, the loss and its gradient (backpropagation
 *        by hand) for the NNUE network.
 *
 * Forward, for one sample with S and N the active features of the side to
 * move and of the other side (at most 32 each), crelu = clipped ReLU:
 *
 *   z0s = b0 + sum_{f in S} W0[f]        z0n = b0 + sum_{f in N} W0[f]   (256 each)
 *   a   = [crelu(z0s), crelu(z0n)]                                       (512)
 *   z1  = W1 a + b1,   h = crelu(z1)                                     (32)
 *   y   = w2 . h + b2                     (units of 400 cp: y = 1 means +400 cp)
 *
 * The sums over S and N are the accumulator of the inference code, in float:
 * multiplying a 768-wide 0/1 vector by W0 just adds the rows of the active
 * features.
 *
 * Loss over a batch of B samples with targets t (also in units of 400 cp):
 *
 *   L = (1/B) sum (sigmoid(y) - sigmoid(t))^2
 *
 * Why sigmoid space: sigmoid(cp / 400) is roughly a win probability, so
 * being 200 cp off at +2000 (a won position either way) costs almost
 * nothing, while 200 cp off at 0 costs a lot. A plain MSE on centipawns
 * would spend the network's capacity on the huge scores.
 *
 * Backward (chain rule, from the loss back to the inputs). With
 * sy = sigmoid(y), st = sigmoid(t) and sigmoid' = s (1 - s):
 *
 *   dy   = 2 (sy - st) sy (1 - sy) / B
 *   gw2 += dy h,   gb2 += dy,   dh = w2 dy
 *   dz1  = dh * 1[0 < z1 < 1]                      (clipped ReLU)
 *   gW1 += dz1 a^T,   gb1 += dz1,   da = W1^T dz1
 *   dz0s = da[0:256]   * 1[0 < z0s < 1]
 *   dz0n = da[256:512] * 1[0 < z0n < 1]
 *   gW0[f] += dz0s for f in S,   gW0[f] += dz0n for f in N
 *   gb0 += dz0s + dz0n
 *
 * The first layer's gradient is sparse: only the <= 64 rows of W0 whose
 * features are active get anything, out of 768. Both perspectives share W0
 * and b0, so each receives the sum of both perspectives' gradients.
 */
#pragma once

#include <cstddef>
#include <span>

#include "nnue/train/float_network.hpp"
#include "nnue/train/sample.hpp"

namespace chess::nnue::train {

/**
 * @brief The forward pass for one sample.
 * @param net The network.
 * @param sample The sample (its target is ignored).
 * @return y, in units of OutputScale (multiply by 400 for centipawns).
 */
template <class Real>
Real forward(const FloatNetwork<Real>& net, const Sample& sample);

/**
 * @brief The loss of a batch, without gradients (for the gradient check
 *        and for reporting).
 * @param net The network.
 * @param samples The batch.
 * @return mean over the batch of (sigmoid(y) - sigmoid(t))^2.
 */
template <class Real>
double batch_loss(const FloatNetwork<Real>& net, std::span<const Sample> samples);

/**
 * @brief Adds to `grads` the gradient of (1 / batch_size) * sum over
 *        `samples` of (sigmoid(y) - sigmoid(t))^2. Called on a slice
 *        (shard) of a batch, so batch_size may exceed samples.size().
 * @param net The network.
 * @param samples The samples of this slice.
 * @param batch_size Size of the whole batch (the 1/B of the mean).
 * @param grads Gradient to add to, ParameterCount elements in the layout of Tensors.
 * @param touched_rows If not null, [Inputs] flags: set for every W0 row this
 *        call wrote to (so the caller can zero and sum only those rows).
 * @return The sum (not mean) of the squared errors over `samples`.
 */
template <class Real>
double accumulate_gradients(const FloatNetwork<Real>& net, std::span<const Sample> samples, std::size_t batch_size,
                            std::span<Real> grads, bool* touched_rows = nullptr);

/**
 * @brief The loss and gradient of a whole batch: grads is overwritten.
 * @param net The network.
 * @param samples The batch.
 * @param grads Output, resized to ParameterCount.
 * @return The mean loss.
 */
template <class Real>
double loss_and_gradients(const FloatNetwork<Real>& net, std::span<const Sample> samples, std::vector<Real>& grads);

}  // namespace chess::nnue::train
