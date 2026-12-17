/**
 * @file dense.hpp
 * @brief The forward and backward pass of a fully connected layer and of the
 *        clipped ReLU, for one sample, over raw arrays. Nothing here knows
 *        about chess: the NNUE trainer uses it for its dense layers, and any
 *        other small network (an image classifier) can too.
 *
 * Notation for one layer with `in` inputs and `out` outputs, weights W stored
 * row-major as W[out][in] (row j holds the weights into output j):
 *
 *   forward:   y = W x + b              y_j = b_j + sum_i W[j][i] x_i
 *
 * Backward: given dL/dy (written dy), the chain rule gives
 *
 *   dL/dW[j][i] = dy_j * x_i            (outer product dy x^T)
 *   dL/db_j     = dy_j
 *   dL/dx_i     = sum_j W[j][i] dy_j    (dx = W^T dy)
 *
 * Gradients are *added* to gW and gb, so the caller can sum them over a
 * batch by calling dense_backward once per sample.
 *
 * Clipped ReLU, crelu(z) = min(max(z, 0), 1). Its derivative is 1 inside
 * (0, 1) and 0 outside; at the kinks z = 0 and z = 1 it is undefined and we
 * take 0 (the gradient check avoids those points).
 */
#pragma once

#include <cstddef>

namespace chess::nnue::train {

/**
 * @brief y = W x + b.
 * @param w Weights, [out][in] row-major.
 * @param b Biases, [out].
 * @param x Input, [in].
 * @param y Output, [out]; must not alias x.
 * @param out Number of outputs.
 * @param in Number of inputs.
 */
template <class Real>
void dense_forward(const Real* w, const Real* b, const Real* x, Real* y, int out, int in) {
    // The dot product keeps 8 partial sums (lane k sums the inputs i with
    // i % 8 == k) and adds them at the end. A single running sum would have
    // to be added in order, which the compiler may not vectorize (float
    // addition is not associative); 8 independent sums map straight onto a
    // vector register. The order is still fixed, so results are reproducible.
    constexpr int Lanes = 8;
    for (int j = 0; j < out; ++j) {
        const Real* row = w + static_cast<std::ptrdiff_t>(j) * in;
        Real lane[Lanes] = {};
        int i = 0;
        for (; i + Lanes <= in; i += Lanes)
            for (int k = 0; k < Lanes; ++k) lane[k] += row[i + k] * x[i + k];
        Real sum = 0;
        for (; i < in; ++i) sum += row[i] * x[i];
        for (int k = 0; k < Lanes; ++k) sum += lane[k];
        y[j] = b[j] + sum;
    }
}

/**
 * @brief Backward pass of dense_forward: gW += dy x^T, gb += dy, dx = W^T dy.
 * @param w Weights, [out][in] row-major.
 * @param x The input the forward pass saw, [in].
 * @param dy dL/dy, [out].
 * @param gw Weight gradient to add to, [out][in].
 * @param gb Bias gradient to add to, [out].
 * @param dx dL/dx, [in]: overwritten; nullptr if not needed (first layer).
 * @param out Number of outputs.
 * @param in Number of inputs.
 * @note Rows with dy_j == 0 (common after a clipped ReLU) are skipped: adding
 *       0 * x would change nothing, so the result is the same, only faster.
 */
template <class Real>
void dense_backward(const Real* w, const Real* x, const Real* dy, Real* gw, Real* gb, Real* dx, int out, int in) {
    if (dx != nullptr)
        for (int i = 0; i < in; ++i) dx[i] = 0;
    for (int j = 0; j < out; ++j) {
        const Real g = dy[j];
        if (g == 0) continue;
        gb[j] += g;
        Real* grow = gw + static_cast<std::ptrdiff_t>(j) * in;
        for (int i = 0; i < in; ++i) grow[i] += g * x[i];
        if (dx != nullptr) {
            const Real* row = w + static_cast<std::ptrdiff_t>(j) * in;
            for (int i = 0; i < in; ++i) dx[i] += row[i] * g;
        }
    }
}

/**
 * @brief a = crelu(z) = min(max(z, 0), 1), elementwise.
 * @param z Pre-activations, [n].
 * @param a Activations, [n]; may alias z.
 * @param n Length.
 */
template <class Real>
void clipped_relu_forward(const Real* z, Real* a, int n) {
    for (int i = 0; i < n; ++i) a[i] = z[i] < Real(0) ? Real(0) : (z[i] > Real(1) ? Real(1) : z[i]);
}

/**
 * @brief dz = da * crelu'(z): the gradient passes only where 0 < z < 1.
 * @param z The pre-activations of the forward pass, [n].
 * @param da dL/da, [n].
 * @param dz dL/dz, [n]; may alias da.
 * @param n Length.
 */
template <class Real>
void clipped_relu_backward(const Real* z, const Real* da, Real* dz, int n) {
    for (int i = 0; i < n; ++i) dz[i] = (z[i] > Real(0) && z[i] < Real(1)) ? da[i] : Real(0);
}

}  // namespace chess::nnue::train
