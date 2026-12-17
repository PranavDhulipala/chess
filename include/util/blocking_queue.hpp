/**
 * @file blocking_queue.hpp
 * @brief BlockingQueue, a thread-safe FIFO queue with a capacity limit.
 *
 * - push() blocks while the queue is full. That is backpressure: a fast
 *   producer is slowed to the speed of the consumer instead of using
 *   unbounded memory.
 * - pop() blocks while the queue is empty.
 * - close() wakes everyone up: push() then fails, and pop() still drains what
 *   is left, returning std::nullopt once the queue is empty.
 *
 * One mutex protects everything; two condition variables say why a thread
 * waits (for an item, or for room), so notify_one() wakes the right kind of
 * thread.
 */
#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <mutex>
#include <optional>
#include <vector>

namespace chess {

/**
 * @brief A bounded multi-producer, multi-consumer FIFO queue.
 *
 * Every member function is safe to call from any thread.
 */
template <typename T>
class BlockingQueue {
public:
    /**
     * @brief Creates an empty, open queue.
     * @param capacity The most items it holds at once; 0 is treated as 1.
     */
    explicit BlockingQueue(std::size_t capacity) : capacity_(capacity == 0 ? 1 : capacity) {}
    BlockingQueue(const BlockingQueue&) = delete;
    BlockingQueue& operator=(const BlockingQueue&) = delete;

    /**
     * @brief Appends an item, blocking while the queue is full.
     * @param value The item.
     * @return False if the queue is or becomes closed; the item is then dropped.
     */
    bool push(T value) {
        std::unique_lock lock(mutex_);
        not_full_.wait(lock, [&] { return closed_ || items_.size() < capacity_; });
        if (closed_) return false;
        items_.push_back(std::move(value));
        lock.unlock();  // notify after unlocking so the woken thread doesn't block on the mutex
        not_empty_.notify_one();
        return true;
    }

    /**
     * @brief Appends an item if there is room, without blocking.
     * @param value The item; taken by reference so a failed push leaves it untouched.
     * @return False if the queue is full or closed.
     */
    bool try_push(T&& value) {
        {
            std::lock_guard lock(mutex_);
            if (closed_ || items_.size() >= capacity_) return false;
            items_.push_back(std::move(value));
        }
        not_empty_.notify_one();
        return true;
    }

    /**
     * @brief Removes the oldest item, blocking while the queue is empty and open.
     * @return The item, or std::nullopt once the queue is closed and drained.
     */
    std::optional<T> pop() {
        std::unique_lock lock(mutex_);
        not_empty_.wait(lock, [&] { return closed_ || !items_.empty(); });
        return take_front(lock);
    }

    /**
     * @brief Like pop(), but gives up after a timeout.
     * @param timeout How long to wait for an item.
     * @return The item, or std::nullopt if the wait timed out or the queue is
     *         closed and drained; check closed() to tell them apart.
     */
    template <typename Rep, typename Period>
    std::optional<T> pop_for(std::chrono::duration<Rep, Period> timeout) {
        std::unique_lock lock(mutex_);
        if (!not_empty_.wait_for(lock, timeout, [&] { return closed_ || !items_.empty(); })) return std::nullopt;
        return take_front(lock);
    }

    /**
     * @brief Removes everything queued right now, e.g. to cancel pending work.
     * @return The removed items, oldest first.
     */
    std::vector<T> drain() {
        std::vector<T> out;
        {
            std::lock_guard lock(mutex_);
            out.reserve(items_.size());
            for (auto& item : items_) out.push_back(std::move(item));
            items_.clear();
        }
        not_full_.notify_all();
        return out;
    }

    /** @brief Closes the queue and wakes every waiting thread; closing twice is harmless. */
    void close() {
        {
            std::lock_guard lock(mutex_);
            closed_ = true;
        }
        not_empty_.notify_all();
        not_full_.notify_all();
    }

    /** @brief True once close() has been called. */
    bool closed() const {
        std::lock_guard lock(mutex_);
        return closed_;
    }


private:
    // `lock` must hold mutex_; it is released before a producer is woken.
    std::optional<T> take_front(std::unique_lock<std::mutex>& lock) {
        if (items_.empty()) return std::nullopt;  // closed and drained
        T value = std::move(items_.front());
        items_.pop_front();
        lock.unlock();
        not_full_.notify_one();
        return value;
    }

    mutable std::mutex mutex_;
    std::condition_variable not_empty_;
    std::condition_variable not_full_;
    std::deque<T> items_;
    const std::size_t capacity_;
    bool closed_ = false;
};

}  // namespace chess
