/**
 * @file adam.cpp
 * @brief The Adam update (the formulas are in adam.hpp).
 */
#include "nnue/train/adam.hpp"

#include <cassert>
#include <cmath>

namespace chess::nnue::train {

Adam::Adam(std::size_t count, AdamOptions options) : options_(options), m_(count, 0.0f), v_(count, 0.0f) {}

void Adam::step(std::span<float> params, std::span<const float> grads) {
    begin_step();
    update(params, grads, 0);
}

void Adam::begin_step() {
    ++t_;
    // beta^t in double: in float, 0.999^t loses digits after a few thousand steps.
    correction1_ = static_cast<float>(1.0 - std::pow(static_cast<double>(options_.beta1), static_cast<double>(t_)));
    correction2_ = static_cast<float>(1.0 - std::pow(static_cast<double>(options_.beta2), static_cast<double>(t_)));
}

void Adam::update(std::span<float> params, std::span<const float> grads, std::size_t first) {
    assert(params.size() == grads.size() && first + params.size() <= m_.size());
    const float b1 = options_.beta1, b2 = options_.beta2;
    float* m = m_.data() + first;
    float* v = v_.data() + first;
    for (std::size_t i = 0; i < params.size(); ++i) {
        const float g = grads[i];
        m[i] = b1 * m[i] + (1.0f - b1) * g;
        v[i] = b2 * v[i] + (1.0f - b2) * g * g;
        const float m_hat = m[i] / correction1_;
        const float v_hat = v[i] / correction2_;
        params[i] -= options_.lr * m_hat / (std::sqrt(v_hat) + options_.eps);
    }
}

}  // namespace chess::nnue::train
