/**
 * @file backprop.cpp
 * @brief Forward pass, loss and hand-written backward pass of the NNUE
 *        network (the math is written out in backprop.hpp).
 */
#include "nnue/train/backprop.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include "nnue/features.hpp"
#include "nnue/train/dense.hpp"

namespace chess::nnue::train {

float target_from_cp(int cp) {
    return static_cast<float>(std::clamp(cp, -MaxLabelCp, MaxLabelCp)) / static_cast<float>(OutputScale);
}

Sample make_sample(const Position& pos, int cp) {
    Sample s;
    const FeatureList us = active_features(pos, pos.side_to_move());
    const FeatureList them = active_features(pos, ~pos.side_to_move());
    s.count = static_cast<std::uint8_t>(us.size);
    s.stm = us.indices;
    s.nstm = them.indices;
    s.target = target_from_cp(cp);
    return s;
}

namespace {

template <class Real>
Real sigmoid(Real x) {
    return Real(1) / (Real(1) + std::exp(-x));
}

// Everything the backward pass needs from the forward pass of one sample.
template <class Real>
struct Activations {
    std::array<Real, std::size_t{2} * Hidden> z0;  // [z0s, z0n]: accumulators before the clipped ReLU
    std::array<Real, std::size_t{2} * Hidden> a;   // crelu(z0)
    std::array<Real, L1> z1;
    std::array<Real, L1> h;
    Real y;
};

// The feature transformer for one perspective: z = b0 + the sum of the
// active rows of W0. This is a "sparse matrix times dense matrix" product
// done the cheap way: the input is a 0/1 vector, so no multiplications.
template <class Real>
void accumulate(const FloatNetwork<Real>& net, const std::uint16_t* features, int count, Real* z) {
    const Real* b0 = net.data(Tensor::b0);
    const Real* w0 = net.data(Tensor::W0);
    std::copy(b0, b0 + Hidden, z);
    for (int k = 0; k < count; ++k) {
        const Real* row = w0 + static_cast<std::ptrdiff_t>(features[k]) * Hidden;
        for (int i = 0; i < Hidden; ++i) z[i] += row[i];
    }
}

template <class Real>
void forward_into(const FloatNetwork<Real>& net, const Sample& s, Activations<Real>& act) {
    accumulate(net, s.stm.data(), s.count, act.z0.data());
    accumulate(net, s.nstm.data(), s.count, act.z0.data() + Hidden);
    clipped_relu_forward(act.z0.data(), act.a.data(), 2 * Hidden);
    dense_forward(net.data(Tensor::W1), net.data(Tensor::b1), act.a.data(), act.z1.data(), L1, 2 * Hidden);
    clipped_relu_forward(act.z1.data(), act.h.data(), L1);
    dense_forward(net.data(Tensor::w2), net.data(Tensor::b2), act.h.data(), &act.y, 1, L1);
}

}  // namespace

template <class Real>
Real forward(const FloatNetwork<Real>& net, const Sample& sample) {
    Activations<Real> act{};
    forward_into(net, sample, act);
    return act.y;
}

template <class Real>
double batch_loss(const FloatNetwork<Real>& net, std::span<const Sample> samples) {
    double sum = 0;
    for (const Sample& s : samples) {
        const Real e = sigmoid(forward(net, s)) - sigmoid(static_cast<Real>(s.target));
        sum += static_cast<double>(e * e);
    }
    return samples.empty() ? 0.0 : sum / static_cast<double>(samples.size());
}

template <class Real>
double accumulate_gradients(const FloatNetwork<Real>& net, std::span<const Sample> samples, std::size_t batch_size,
                            std::span<Real> grads, bool* touched_rows) {
    Real* g = grads.data();
    Real* gw0 = g + info(Tensor::W0).offset;
    Real* gb0 = g + info(Tensor::b0).offset;
    Real* gw1 = g + info(Tensor::W1).offset;
    Real* gb1 = g + info(Tensor::b1).offset;
    Real* gw2 = g + info(Tensor::w2).offset;
    Real* gb2 = g + info(Tensor::b2).offset;
    const Real inv_batch = Real(1) / static_cast<Real>(batch_size);

    Activations<Real> act{};
    std::array<Real, L1> dz1{};
    std::array<Real, std::size_t{2} * Hidden> dz0{};  // dL/da, then masked in place into dL/dz0
    double sse = 0;
    for (const Sample& s : samples) {
        forward_into(net, s, act);

        // Loss and dL/dy. d/dy (sigmoid(y) - st)^2 = 2 (sy - st) * sy (1 - sy).
        const Real sy = sigmoid(act.y);
        const Real st = sigmoid(static_cast<Real>(s.target));
        const Real err = sy - st;
        sse += static_cast<double>(err * err);
        Real dy = Real(2) * err * sy * (Real(1) - sy) * inv_batch;

        // Output layer (1 x 32): gw2 += dy h, gb2 += dy, dh = w2 dy (into dz1).
        dense_backward(net.data(Tensor::w2), act.h.data(), &dy, gw2, gb2, dz1.data(), 1, L1);
        // Through h = crelu(z1).
        clipped_relu_backward(act.z1.data(), dz1.data(), dz1.data(), L1);
        // Layer 1 (32 x 512): gW1 += dz1 a^T, gb1 += dz1, da = W1^T dz1.
        dense_backward(net.data(Tensor::W1), act.a.data(), dz1.data(), gw1, gb1, dz0.data(), L1, 2 * Hidden);
        // Through a = crelu(z0), both halves at once.
        clipped_relu_backward(act.z0.data(), dz0.data(), dz0.data(), 2 * Hidden);

        // Feature transformer. z0s = b0 + sum W0[f], so dL/dW0[f] = dz0s for
        // every active f (and the same for the other perspective), and b0
        // collects both halves. Only the active rows are touched: this is the
        // sparse scatter-add that makes training the 768-input layer cheap.
        const Real* dz0s = dz0.data();
        const Real* dz0n = dz0.data() + Hidden;
        for (int i = 0; i < Hidden; ++i) gb0[i] += dz0s[i] + dz0n[i];
        for (int k = 0; k < s.count; ++k) {
            Real* row_s = gw0 + static_cast<std::ptrdiff_t>(s.stm[static_cast<std::size_t>(k)]) * Hidden;
            for (int i = 0; i < Hidden; ++i) row_s[i] += dz0s[i];
            Real* row_n = gw0 + static_cast<std::ptrdiff_t>(s.nstm[static_cast<std::size_t>(k)]) * Hidden;
            for (int i = 0; i < Hidden; ++i) row_n[i] += dz0n[i];
            if (touched_rows != nullptr) {
                touched_rows[s.stm[static_cast<std::size_t>(k)]] = true;
                touched_rows[s.nstm[static_cast<std::size_t>(k)]] = true;
            }
        }
    }
    return sse;
}

template <class Real>
double loss_and_gradients(const FloatNetwork<Real>& net, std::span<const Sample> samples, std::vector<Real>& grads) {
    grads.assign(ParameterCount, Real(0));
    const double sse = accumulate_gradients(net, samples, samples.size(), std::span<Real>(grads));
    return samples.empty() ? 0.0 : sse / static_cast<double>(samples.size());
}

template float forward<float>(const FloatNetwork<float>&, const Sample&);
template double forward<double>(const FloatNetwork<double>&, const Sample&);
template double batch_loss<float>(const FloatNetwork<float>&, std::span<const Sample>);
template double batch_loss<double>(const FloatNetwork<double>&, std::span<const Sample>);
template double accumulate_gradients<float>(const FloatNetwork<float>&, std::span<const Sample>, std::size_t,
                                            std::span<float>, bool*);
template double accumulate_gradients<double>(const FloatNetwork<double>&, std::span<const Sample>, std::size_t,
                                             std::span<double>, bool*);
template double loss_and_gradients<float>(const FloatNetwork<float>&, std::span<const Sample>, std::vector<float>&);
template double loss_and_gradients<double>(const FloatNetwork<double>&, std::span<const Sample>, std::vector<double>&);

}  // namespace chess::nnue::train
