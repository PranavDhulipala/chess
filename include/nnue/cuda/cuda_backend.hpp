/**
 * @file cuda_backend.hpp
 * @brief Batched NNUE evaluation on an NVIDIA GPU (optional).
 *
 * Built only when CMake finds a CUDA compiler (check_language(CUDA)); the
 * target chess_nnue_cuda then defines CHESS_HAS_CUDA for its users.
 *
 * This header is compiled both by nvcc (C++17) and by the C++23 compiler, so
 * it uses nothing newer than C++17 and only the plain types of layout.hpp.
 * Callers pass PositionBatch's arrays:
 *
 *   cuda::Device gpu(network.view());
 *   gpu.evaluate(batch.indices().data(), batch.capacity(), batch.size(),
 *                batch.max_active(), out.data());
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

#include "nnue/layout.hpp"

namespace chess::nnue::cuda {

/** @brief Whether the CUDA runtime sees at least one device. */
bool device_available();

/**
 * @brief A network's weights on the GPU, plus the streams and buffers that
 *        feed it batches.
 * @note Not thread-safe: one evaluate() at a time.
 */
class Device {
public:
    /**
     * @brief Copies the weights to the GPU once and sets up the streams.
     * @param net The network; only read during the constructor.
     * @param streams How many CUDA streams overlap copies and kernels (at least 1).
     * @throws std::runtime_error on CUDA errors.
     */
    explicit Device(const NetworkView& net, int streams = 2);
    ~Device();
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    /**
     * @brief Evaluates a batch of positions; returns when every result is in `out`.
     * @param indices PositionBatch's SoA array, [2][MaxActive][stride].
     * @param stride The batch capacity.
     * @param count Positions 0..count-1 are evaluated.
     * @param max_active The most pieces of any of those positions.
     * @param out Receives `count` raw outputs (the same values as Evaluator::evaluate_raw).
     * @throws std::runtime_error on CUDA errors.
     */
    void evaluate(const std::uint16_t* indices, std::size_t stride, std::size_t count, int max_active,
                  std::int32_t* out);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace chess::nnue::cuda
