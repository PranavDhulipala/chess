/**
 * @file gpu_trainer.hpp
 * @brief The GPU as a TrainerBackend: packs each batch the way the CUDA
 *        kernels want it and runs the step on the device (cuda_trainer.hpp).
 *        Built only with a CUDA compiler (CHESS_HAS_CUDA_TRAINER).
 */
#pragma once

#include <memory>
#include <span>
#include <vector>

#include "nnue/train/adam.hpp"
#include "nnue/train/cuda/cuda_trainer.hpp"
#include "nnue/train/trainer.hpp"

namespace chess::nnue::train {

/**
 * @brief Training steps on the GPU; the same results as CpuTrainer up to
 *        float rounding (the sums run in another order).
 */
class GpuTrainer final : public TrainerBackend {
public:
    /**
     * @brief Copies the network to the GPU.
     * @param initial The starting weights.
     * @param adam The optimizer settings.
     * @param max_batch The largest batch step() will get.
     * @param reduction Ordered (deterministic, the default) or Atomic.
     * @throws std::runtime_error if there is no device, not enough free
     *         memory, or any other CUDA error.
     */
    GpuTrainer(const FloatNetwork<float>& initial, AdamOptions adam, int max_batch,
               cuda::Reduction reduction = cuda::Reduction::Ordered);

    /**
     * @brief Packs the batch ([2][MaxActive][n] indices, targets) and runs one step on the GPU.
     * @param batch The samples, at most max_batch.
     * @return The batch's mean loss before the step.
     * @throws std::invalid_argument for an empty or too large batch; std::runtime_error on CUDA errors.
     */
    double step(std::span<const Sample> batch) override;

    /**
     * @brief Copies the network back from the GPU.
     * @return The network as trained so far.
     */
    FloatNetwork<float> network() const override;

    /**
     * @brief The gradient of the last step (for tests).
     * @return ParameterCount elements.
     */
    std::vector<float> last_gradient() const;

private:
    std::unique_ptr<cuda::Trainer> device_;
    std::vector<std::uint16_t> indices_;  // [2][MaxActive][n], the PositionBatch layout
    std::vector<float> targets_;
};

}  // namespace chess::nnue::train
