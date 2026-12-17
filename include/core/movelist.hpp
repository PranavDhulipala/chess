/**
 * @file movelist.hpp
 * @brief MoveList, a fixed-capacity, allocation-free list of moves on the stack.
 *
 * No chess position has more than 218 legal moves, so 256 slots always
 * suffice and the move generator never touches the heap. The slots are left
 * uninitialised (a union member is not constructed until we construct it), so
 * creating a MoveList costs nothing, unlike std::array<Move, 256>, which would
 * initialise 256 moves at every search node.
 */
#pragma once

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <memory>
#include <span>

#include "core/types.hpp"

namespace chess {

/**
 * @brief A list of at most 256 moves stored inline.
 *
 * Exceeding the capacity is a bug, caught by an assert in debug builds only.
 */
class MoveList {
public:
    static constexpr std::size_t Capacity = 256;
    using value_type = Move;
    using iterator = Move*;
    using const_iterator = const Move*;

    /** @brief An empty list; the slots stay unconstructed. */
    MoveList() noexcept {}
    /** @brief Copies only the live moves. */
    MoveList(const MoveList& other) noexcept { *this = other; }
    /** @brief Copies only the live moves, not all 256 slots. */
    MoveList& operator=(const MoveList& other) noexcept {
        size_ = other.size_;
        std::copy_n(other.moves_, size_, moves_);
        return *this;
    }
    // Move is trivially destructible, so there is nothing to destroy.
    ~MoveList() = default;

    /**
     * @brief Appends a move.
     * @param m The move.
     * @note The list must not be full.
     */
    void push_back(const Move& m) noexcept {
        assert(size_ < Capacity && "MoveList overflow");
        std::construct_at(moves_ + size_, m);  // the slot was never constructed
        ++size_;
    }

    /** @brief Removes every move. */
    void clear() noexcept { size_ = 0; }
    /**
     * @brief Keeps only the first `n` moves.
     * @param n The new size; must not exceed size().
     */
    void resize_down(std::size_t n) noexcept {
        assert(n <= size_);
        size_ = n;
    }
    /** @brief The number of moves. */
    [[nodiscard]] std::size_t size() const noexcept { return size_; }
    /** @brief True if the list holds no moves. */
    [[nodiscard]] bool empty() const noexcept { return size_ == 0; }

    /** @brief Iterator to the first move. */
    Move* begin() noexcept { return moves_; }
    /** @brief Iterator past the last move. */
    Move* end() noexcept { return moves_ + size_; }
    /** @brief Iterator to the first move. */
    const Move* begin() const noexcept { return moves_; }
    /** @brief Iterator past the last move. */
    const Move* end() const noexcept { return moves_ + size_; }
    /** @brief Pointer to the first move. */
    Move* data() noexcept { return moves_; }
    /** @brief Pointer to the first move. */
    const Move* data() const noexcept { return moves_; }
    /** @brief The move at index `i`; unchecked, `i` must be below size(). */
    Move& operator[](std::size_t i) noexcept { return moves_[i]; }
    /** @brief The move at index `i`; unchecked, `i` must be below size(). */
    const Move& operator[](std::size_t i) const noexcept { return moves_[i]; }

    /**
     * @brief Linear search for a move.
     * @param m The move to look for.
     * @return True if `m` is in the list.
     */
    [[nodiscard]] bool contains(const Move& m) const { return std::find(begin(), end(), m) != end(); }
    /** @brief A view of the live moves. */
    operator std::span<const Move>() const noexcept { return {moves_, size_}; }

private:
    std::size_t size_ = 0;
    union {
        Move moves_[Capacity];
    };
};

}  // namespace chess
