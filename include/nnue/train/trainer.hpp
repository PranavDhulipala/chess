/**
 * @file trainer.hpp
 * @brief The training loop (epochs, shuffling, batches) and the CPU
 *        backend that does one optimizer step on a batch with several
 *        threads, deterministically.
 *
 * Determinism with threads. Floating-point addition is not associative:
 * (a + b) + c and a + (b + c) can differ in the last bit, and Adam turns a
 * last-bit difference into a different weight later. So the batch is always
 * cut into the same Shards (8) contiguous slices, whatever the thread
 * count; each slice's gradient goes into its own buffer, computed
 * sequentially; and the buffers are summed in slice order. Which thread
 * computed which slice no longer matters: 1 thread or 16 give the same bytes.
 *
 * The GPU backend (when built) implements the same TrainerBackend interface,
 * so the loop does not care where a step runs.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <vector>

#include "nnue/train/adam.hpp"
#include "nnue/train/data_file.hpp"
#include "nnue/train/float_network.hpp"
#include "nnue/train/sample.hpp"

namespace chess::nnue::train {

/** @brief The number of gradient slices per batch: fixed, so results do not depend on the thread count. */
inline constexpr int Shards = 8;

/**
 * @brief Does one optimizer step on a batch: gradient, Adam, clamping.
 *        Owns the network, the optimizer state and any scratch memory.
 */
class TrainerBackend {
public:
    /** @brief Virtual: backends are owned through the interface. */
    virtual ~TrainerBackend() = default;

    /**
     * @brief One step on one batch.
     * @param batch The samples (any size > 0; the last batch of an epoch may be short).
     * @return The batch's mean loss, before the step.
     */
    virtual double step(std::span<const Sample> batch) = 0;

    /**
     * @brief The network as trained so far.
     * @return A copy of the float network.
     */
    virtual FloatNetwork<float> network() const = 0;
};

/**
 * @brief The CPU backend: sharded gradients on a small thread pool, Adam,
 *        then clamp_for_quantization. The reference the GPU backend is
 *        tested against.
 */
class CpuTrainer final : public TrainerBackend {
public:
    /**
     * @brief Starts from a network.
     * @param initial The starting weights.
     * @param adam The optimizer settings.
     * @param threads Worker threads including the caller (>= 1).
     */
    CpuTrainer(FloatNetwork<float> initial, AdamOptions adam, int threads);
    /** @brief Stops and joins the worker threads. */
    ~CpuTrainer() override;

    /**
     * @brief One step: sharded gradients, the sum in shard order, Adam, clamping.
     * @param batch The samples.
     * @return The batch's mean loss before the step.
     */
    double step(std::span<const Sample> batch) override;

    /**
     * @brief The network as trained so far.
     * @return A copy.
     */
    FloatNetwork<float> network() const override { return net_; }

    /**
     * @brief The summed gradient of the last step (for tests: compare with
     *        a single-threaded loss_and_gradients).
     * @return ParameterCount elements.
     */
    const std::vector<float>& last_gradient() const { return grad_; }

private:
    class Pool;
    FloatNetwork<float> net_;
    Adam adam_;
    std::unique_ptr<Pool> pool_;
    std::vector<std::vector<float>> shard_grads_;  // [Shards][ParameterCount]
    std::vector<std::array<bool, Inputs>> shard_rows_;  // [Shards]: W0 rows the shard wrote
    std::vector<float> grad_;                      // the sum, in shard order
};

/**
 * @brief Training settings (the defaults are the recipe of the shipped network).
 */
struct TrainOptions {
    int epochs = 12;           // passes over the data
    int batch = 256;           // samples per optimizer step
    std::uint64_t seed = 1;    // shuffling seed
};

/**
 * @brief What the loop reports after each epoch.
 */
struct EpochReport {
    int epoch = 0;         // 1-based
    double loss = 0;       // mean training loss over the epoch
    double seconds = 0;    // wall time of the epoch
    std::size_t samples = 0;  // samples seen in the epoch
};

/**
 * @brief The training loop: each epoch shuffles the data (Fisher-Yates,
 *        seeded) and runs backend.step on consecutive batches.
 * @param backend Where the steps run.
 * @param data The training set.
 * @param options Epochs, batch size, seed.
 * @param on_epoch Called after every epoch (may be empty).
 * @return The loss of every epoch.
 */
std::vector<double> train_epochs(TrainerBackend& backend, std::span<const Record> data, const TrainOptions& options,
                                 const std::function<void(const EpochReport&)>& on_epoch = {});

}  // namespace chess::nnue::train
