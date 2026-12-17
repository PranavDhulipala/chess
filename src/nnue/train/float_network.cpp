/**
 * @file float_network.cpp
 * @brief Initialization and clamping of the float network.
 */
#include "nnue/train/float_network.hpp"

#include <algorithm>
#include <cmath>

#include "nnue/train/random.hpp"

namespace chess::nnue::train {

template <class Real>
FloatNetwork<Real> initial_network(std::uint64_t seed) {
    FloatNetwork<Real> net;
    Rng rng(seed);
    // The draws are made in double and rounded once, so the float and double
    // networks from one seed are the same network (up to float rounding).
    for (Real& w : net.tensor(Tensor::W0)) w = static_cast<Real>(rng.normal(0.0, 0.05));
    for (Real& b : net.tensor(Tensor::b0)) b = static_cast<Real>(0.3);
    const double w1_std = 1.0 / std::sqrt(2.0 * Hidden);
    for (Real& w : net.tensor(Tensor::W1)) w = static_cast<Real>(rng.normal(0.0, w1_std));
    const double w2_std = 1.0 / std::sqrt(static_cast<double>(L1));
    for (Real& w : net.tensor(Tensor::w2)) w = static_cast<Real>(rng.normal(0.0, w2_std));
    // b1 and b2 stay 0.
    return net;
}

template <class Real>
void clamp_for_quantization(FloatNetwork<Real>& net) {
    const auto limit = static_cast<Real>(QuantizedWeightLimit);
    for (Tensor t : {Tensor::W1, Tensor::w2})
        for (Real& w : net.tensor(t)) w = std::clamp(w, -limit, limit);
}

template FloatNetwork<float> initial_network<float>(std::uint64_t);
template FloatNetwork<double> initial_network<double>(std::uint64_t);
template void clamp_for_quantization<float>(FloatNetwork<float>&);
template void clamp_for_quantization<double>(FloatNetwork<double>&);

}  // namespace chess::nnue::train
