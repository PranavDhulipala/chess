/**
 * @file gpu_trainer.cpp
 * @brief GpuTrainer: Sample -> the structure-of-arrays batch of the kernels.
 */
#include "nnue/train/gpu_trainer.hpp"

#include <algorithm>

namespace chess::nnue::train {

GpuTrainer::GpuTrainer(const FloatNetwork<float>& initial, AdamOptions adam, int max_batch, cuda::Reduction reduction)
    : device_(std::make_unique<cuda::Trainer>(initial.params.data(), initial.params.size(),
                                              cuda::AdamSettings{adam.lr, adam.beta1, adam.beta2, adam.eps}, max_batch,
                                              reduction)) {}

double GpuTrainer::step(std::span<const Sample> batch) {
    // Structure of arrays: slot k of perspective p of all samples is
    // contiguous, so the threads that read it (one block per sample) touch
    // neighbouring addresses. 0xFFFF marks "no more pieces".
    const std::size_t n = batch.size();
    indices_.assign(2 * MaxActive * n, 0xFFFF);
    targets_.resize(n);
    for (std::size_t b = 0; b < n; ++b) {
        const Sample& s = batch[b];
        for (int k = 0; k < s.count; ++k) {
            indices_[static_cast<std::size_t>(k) * n + b] = s.stm[static_cast<std::size_t>(k)];
            indices_[static_cast<std::size_t>(MaxActive + k) * n + b] = s.nstm[static_cast<std::size_t>(k)];
        }
        targets_[b] = s.target;
    }
    return device_->step(indices_.data(), targets_.data(), static_cast<int>(n));
}

FloatNetwork<float> GpuTrainer::network() const {
    FloatNetwork<float> net;
    device_->download(net.params.data());
    return net;
}

std::vector<float> GpuTrainer::last_gradient() const {
    std::vector<float> g(ParameterCount);
    device_->download_gradient(g.data());
    return g;
}

}  // namespace chess::nnue::train
