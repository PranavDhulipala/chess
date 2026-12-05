#pragma once
// Batched evaluation (track 10B): many positions at once, the way a GPU (or
// a training loop) wants them.
//
// The batch is stored as a *structure of arrays* (SoA). For feature slot k of
// perspective p, the indices of all positions are contiguous:
//
//   indices[(p * MaxActive + k) * capacity + b]     b = position in the batch
//
// Perspective 0 is the side to move, 1 the other side, so the accumulators
// come out already in the order the first layer wants.
//
// Why SoA: the dense layer then processes "the same weight times input i of
// every position" in one contiguous sweep over b. On a CPU that loop
// vectorizes across positions; on a GPU, neighbouring threads (positions)
// read neighbouring addresses, which coalesces into few memory transactions.
// The AoS layout (all of position 0, then all of position 1, ...) would make
// those same reads strided.

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/position.hpp"
#include "nnue/layout.hpp"
#include "nnue/network.hpp"

namespace chess::nnue {

class PositionBatch {
public:
    static constexpr std::uint16_t Padding = 0xFFFF;  // "no feature in this slot"

    explicit PositionBatch(std::size_t capacity);

    std::size_t size() const { return size_; }
    std::size_t capacity() const { return capacity_; }
    bool full() const { return size_ == capacity_; }
    // The most pieces of any position in the batch: loops over slots stop here.
    int max_active() const { return max_active_; }

    void clear();
    // Appends a position. Throws std::length_error when the batch is full.
    void add(const Position& pos);

    // Slot k of perspective p (0 = side to move), for positions 0..size()-1.
    std::span<const std::uint16_t> slot(int perspective, int k) const {
        return {indices_.data() + (static_cast<std::size_t>(perspective) * MaxActive + static_cast<std::size_t>(k)) * capacity_, size_};
    }
    // The whole array: 2 * MaxActive * capacity() entries.
    std::span<const std::uint16_t> indices() const { return indices_; }

private:
    std::size_t capacity_;
    std::size_t size_ = 0;
    int max_active_ = 0;
    std::vector<std::uint16_t> indices_;
};

// Raw network outputs (as Evaluator::evaluate_raw) of every position in the
// batch, computed on the CPU with the SoA layout. `out` must hold batch.size().
void evaluate_batch_cpu(const Network& net, const PositionBatch& batch, std::span<std::int32_t> out);
std::vector<std::int32_t> evaluate_batch_cpu(const Network& net, const PositionBatch& batch);

}  // namespace chess::nnue
