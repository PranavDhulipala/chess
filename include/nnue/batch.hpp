/**
 * @file batch.hpp
 * @brief Batched evaluation: many positions at once, the way a GPU (or a
 *        training loop) wants them.
 *
 * The batch is stored as a *structure of arrays* (SoA). For feature slot k of
 * perspective p, the indices of all positions are contiguous:
 *
 *   indices[(p * MaxActive + k) * capacity + b]     b = position in the batch
 *
 * Perspective 0 is the side to move, 1 the other side, so the accumulators
 * come out already in the order the first layer wants.
 *
 * Why SoA: the dense layer then processes "the same weight times input i of
 * every position" in one contiguous sweep over b. On a CPU that loop
 * vectorizes across positions; on a GPU, neighbouring threads (positions)
 * read neighbouring addresses, which coalesces into few memory transactions.
 * The AoS layout (all of position 0, then all of position 1, ...) would make
 * those same reads strided.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/position.hpp"
#include "nnue/layout.hpp"
#include "nnue/network.hpp"

namespace chess::nnue {

/** @brief A fixed-capacity batch of positions, as feature indices in SoA layout. */
class PositionBatch {
public:
    static constexpr std::uint16_t Padding = 0xFFFF;  // "no feature in this slot"

    /**
     * @brief Creates an empty batch.
     * @param capacity The most positions it holds.
     * @throws std::invalid_argument if `capacity` is 0.
     */
    explicit PositionBatch(std::size_t capacity);

    /** @brief The number of positions added. */
    std::size_t size() const { return size_; }
    /** @brief The most positions it holds; also the stride of the index array. */
    std::size_t capacity() const { return capacity_; }
    /** @brief Whether size() == capacity(). */
    bool full() const { return size_ == capacity_; }
    /** @brief The most pieces of any position in the batch: loops over slots stop here. */
    int max_active() const { return max_active_; }

    /** @brief Removes every position, keeping the capacity. */
    void clear();
    /**
     * @brief Appends a position.
     * @param pos The position.
     * @throws std::length_error if the batch is full.
     */
    void add(const Position& pos);

    /**
     * @brief One feature slot of every position.
     * @param perspective 0 for the side to move, 1 for the other side.
     * @param k The slot, 0..MaxActive-1.
     * @return size() indices; Padding where a position has fewer pieces.
     */
    std::span<const std::uint16_t> slot(int perspective, int k) const {
        return {indices_.data() + (static_cast<std::size_t>(perspective) * MaxActive + static_cast<std::size_t>(k)) * capacity_, size_};
    }
    /** @brief The whole array: 2 * MaxActive * capacity() entries. */
    std::span<const std::uint16_t> indices() const { return indices_; }

private:
    std::size_t capacity_;
    std::size_t size_ = 0;
    int max_active_ = 0;
    std::vector<std::uint16_t> indices_;
};

/**
 * @brief Evaluates every position of a batch on the CPU, using the SoA layout.
 * @param net The network.
 * @param batch The positions.
 * @param out Receives one raw output per position (as Evaluator::evaluate_raw).
 * @throws std::invalid_argument if `out` holds fewer than batch.size() values.
 */
void evaluate_batch_cpu(const Network& net, const PositionBatch& batch, std::span<std::int32_t> out);
/**
 * @brief Evaluates every position of a batch on the CPU, using the SoA layout.
 * @param net The network.
 * @param batch The positions.
 * @return One raw output per position (as Evaluator::evaluate_raw).
 */
std::vector<std::int32_t> evaluate_batch_cpu(const Network& net, const PositionBatch& batch);

}  // namespace chess::nnue
