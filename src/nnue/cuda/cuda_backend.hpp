#pragma once
// Batched NNUE evaluation on an NVIDIA GPU (track 10B, optional).
//
// Built only when CMake finds a CUDA compiler (check_language(CUDA)); the
// target chess_nnue_cuda then defines CHESSCPP_HAS_CUDA for its users.
//
// This header is compiled both by nvcc (C++17) and by the C++23 compiler, so
// it uses nothing newer than C++17 and only the plain types of layout.hpp.
// Callers pass PositionBatch's arrays:
//
//   cuda::Device gpu(network.view());
//   gpu.evaluate(batch.indices().data(), batch.capacity(), batch.size(),
//                batch.max_active(), out.data());

#include <cstddef>
#include <cstdint>
#include <memory>

#include "nnue/layout.hpp"

namespace chess::nnue::cuda {

// True if the CUDA runtime sees at least one device.
bool device_available();

class Device {
public:
    // Copies the weights to the GPU once. Throws std::runtime_error on CUDA errors.
    explicit Device(const NetworkView& net, int streams = 2);
    ~Device();
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    // indices: PositionBatch's SoA array, [2][MaxActive][stride] with
    // stride = the batch capacity; positions 0..count-1 are evaluated.
    // out: count raw outputs (same values as Evaluator::evaluate_raw).
    void evaluate(const std::uint16_t* indices, std::size_t stride, std::size_t count, int max_active,
                  std::int32_t* out);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace chess::nnue::cuda
