/**
 * @file cuda_trainer.hpp
 * @brief Training steps on an NVIDIA GPU: weights, gradients and the Adam
 *        state live on the device; the host sends each batch's feature
 *        indices and targets.
 *
 * This header is compiled both by the CUDA compiler (as C++17) and by the
 * C++23 compiler, so it uses only C++17 and plain arrays. The C++23 side
 * (gpu_trainer.hpp) wraps it into a TrainerBackend.
 *
 * Parameters use the flat layout of float_network.hpp (W0, b0, W1, b1, w2,
 * b2), so a parameter vector copies between CPU and GPU as one array.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "nnue/layout.hpp"

namespace chess::nnue::train::cuda {

/**
 * @brief True if the CUDA runtime sees at least one device.
 * @return Whether a GPU is usable.
 */
bool device_available();

/**
 * @brief A one-line description of device 0 ("NVIDIA ..., 8.6, 1.9 of 8.0 GB free").
 * @return The text, or why there is no device.
 */
std::string device_description();

/**
 * @brief How gradients of the first layer (W0) are summed over a batch.
 */
enum class Reduction {
    /** Deterministic: the host builds an inverted index (which samples use
     *  each feature), and one block per feature row sums them in sample
     *  order. Same bytes every run. */
    Ordered,
    /** atomicAdd from every sample straight into W0's gradient: no index,
     *  but the order of the additions (and so the last bits) varies. */
    Atomic,
};

/**
 * @brief Adam's settings, as plain floats (adam.hpp is C++20).
 */
struct AdamSettings {
    float lr = 2e-3f;      // learning rate
    float beta1 = 0.9f;    // decay of the gradient average
    float beta2 = 0.999f;  // decay of the squared-gradient average
    float eps = 1e-8f;     // keeps the division finite
};

/**
 * @brief The network, its gradient and Adam state on the GPU, plus
 *        per-batch scratch memory for up to max_batch samples.
 */
class Trainer {
public:
    /**
     * @brief Copies the parameters to the GPU and allocates everything.
     * @param params The initial parameters, `count` floats (the flat layout).
     * @param count Must be the trainer's ParameterCount (213,313).
     * @param adam The optimizer settings.
     * @param max_batch The largest batch step() will get.
     * @param reduction How the W0 gradient is summed.
     * @throws std::runtime_error on any CUDA error, and before allocating if
     *         the device has less free memory than needed (the message says
     *         how much is needed and free).
     */
    Trainer(const float* params, std::size_t count, AdamSettings adam, int max_batch, Reduction reduction);
    /** @brief Waits for the stream and frees the device and pinned memory. */
    ~Trainer();
    Trainer(const Trainer&) = delete;
    Trainer& operator=(const Trainer&) = delete;

    /**
     * @brief One optimizer step: forward, loss, backward, Adam, clamping.
     * @param indices Feature indices, structure of arrays [2][MaxActive][n]
     *        (perspective 0 = side to move), 0xFFFF after the last piece.
     * @param targets n targets in units of OutputScale.
     * @param n Samples in the batch, 1..max_batch.
     * @return The batch's mean loss before the step.
     * @throws std::runtime_error on CUDA errors.
     */
    double step(const std::uint16_t* indices, const float* targets, int n);

    /**
     * @brief Copies the parameters back.
     * @param params Output, ParameterCount floats.
     */
    void download(float* params) const;

    /**
     * @brief Copies the gradient of the last step back (for tests).
     * @param grads Output, ParameterCount floats.
     */
    void download_gradient(float* grads) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace chess::nnue::train::cuda
