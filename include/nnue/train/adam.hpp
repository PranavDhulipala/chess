/**
 * @file adam.hpp
 * @brief The Adam optimizer over one flat vector of float parameters.
 *        Independent of the network: anything that keeps its parameters in
 *        one std::vector<float> (and its gradient in another of the same
 *        layout) can use it.
 *
 * Adam keeps two running averages per parameter, of the gradient g and of
 * its square:
 *
 *   m = beta1 m + (1 - beta1) g          (momentum: smooths the direction)
 *   v = beta2 v + (1 - beta2) g^2        (scale: how large g usually is)
 *
 * Both start at 0, so early on they are biased towards 0; dividing by
 * (1 - beta^t) undoes that ("bias correction"; t = 1, 2, ... counts steps):
 *
 *   m_hat = m / (1 - beta1^t)            v_hat = v / (1 - beta2^t)
 *   p    -= lr * m_hat / (sqrt(v_hat) + eps)
 *
 * The step is about lr in size whatever the gradient's scale, which is why
 * one learning rate works for all layers.
 */
#pragma once

#include <cstddef>
#include <span>
#include <vector>

namespace chess::nnue::train {

/**
 * @brief Adam's hyper-parameters (the usual defaults, lr as the NNUE recipe uses).
 */
struct AdamOptions {
    float lr = 2e-3f;       // learning rate
    float beta1 = 0.9f;     // decay of the gradient average
    float beta2 = 0.999f;   // decay of the squared-gradient average
    float eps = 1e-8f;      // keeps the division finite when v is 0
};

/**
 * @brief Adam state (m and v per parameter, the step count) and the update.
 */
class Adam {
public:
    /**
     * @brief Zeroed state for `count` parameters.
     * @param count Number of parameters.
     * @param options The hyper-parameters.
     */
    Adam(std::size_t count, AdamOptions options);

    /**
     * @brief One full step: begin_step() then update() over all parameters.
     * @param params The parameters, updated in place.
     * @param grads Their gradient, same layout.
     */
    void step(std::span<float> params, std::span<const float> grads);

    /**
     * @brief Starts a step: t += 1 and the bias corrections for this t.
     *        Then call update() on any split of the parameters (from several
     *        threads if wanted: the elements are independent).
     */
    void begin_step();

    /**
     * @brief Updates a contiguous range of the parameters.
     * @param params The parameter range, updated in place.
     * @param grads Its gradient.
     * @param first Index of params[0] in the full parameter vector.
     */
    void update(std::span<float> params, std::span<const float> grads, std::size_t first);

    /**
     * @brief Steps taken so far.
     * @return t.
     */
    long long steps() const { return t_; }

    /**
     * @brief The hyper-parameters.
     * @return The options given at construction.
     */
    const AdamOptions& options() const { return options_; }

    /**
     * @brief Changes the learning rate, keeping the averages (for a schedule).
     * @param lr The new learning rate.
     */
    void set_lr(float lr) { options_.lr = lr; }

private:
    AdamOptions options_;
    std::vector<float> m_;
    std::vector<float> v_;
    long long t_ = 0;
    float correction1_ = 1;  // 1 - beta1^t
    float correction2_ = 1;  // 1 - beta2^t
};

}  // namespace chess::nnue::train
