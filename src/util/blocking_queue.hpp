#pragma once
// A thread-safe FIFO queue with a capacity limit.
//
// - push() blocks while the queue is full: that is *backpressure*, a fast
//   producer is slowed down to the speed of the consumer instead of using
//   unbounded memory.
// - pop() blocks while the queue is empty.
// - close() wakes everyone up: push() then fails, pop() still drains what is
//   left and returns std::nullopt once the queue is empty.
//
// One mutex protects everything; two condition variables say *why* a thread
// waits (for an item, or for room), so notify_one() wakes the right kind of
// thread.

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <mutex>
#include <optional>
#include <vector>

namespace chess {

template <typename T>
class BlockingQueue {
public:
    explicit BlockingQueue(std::size_t capacity) : capacity_(capacity == 0 ? 1 : capacity) {}
    BlockingQueue(const BlockingQueue&) = delete;
    BlockingQueue& operator=(const BlockingQueue&) = delete;

    // Blocks while full. Returns false if the queue is (or becomes) closed.
    bool push(T value) {
        // BEGIN SOLUTION(track4): Wait (with a predicate!) until there is room or the queue is closed; push and wake one consumer.
        std::unique_lock lock(mutex_);
        not_full_.wait(lock, [&] { return closed_ || items_.size() < capacity_; });
        if (closed_) return false;
        items_.push_back(std::move(value));
        lock.unlock();  // notify after unlocking so the woken thread doesn't block on the mutex
        not_empty_.notify_one();
        return true;
        // STUB (void)value;
        // STUB return false;
        // END SOLUTION
    }

    // Never blocks. Returns false if the queue is full or closed; then `value`
    // is left untouched (taken by reference so a failed push doesn't eat it).
    bool try_push(T&& value) {
        {
            std::lock_guard lock(mutex_);
            if (closed_ || items_.size() >= capacity_) return false;
            items_.push_back(std::move(value));
        }
        not_empty_.notify_one();
        return true;
    }

    // Blocks while empty. Returns std::nullopt once the queue is closed and drained.
    std::optional<T> pop() {
        // BEGIN SOLUTION(track4): Wait until there is an item or the queue is closed; take the front item and wake one producer.
        std::unique_lock lock(mutex_);
        not_empty_.wait(lock, [&] { return closed_ || !items_.empty(); });
        return take_front(lock);
        // STUB return std::nullopt;
        // END SOLUTION
    }

    // Like pop(), but gives up after `timeout`. std::nullopt means "timed out"
    // or "closed and drained": check closed() to tell them apart.
    template <typename Rep, typename Period>
    std::optional<T> pop_for(std::chrono::duration<Rep, Period> timeout) {
        // BEGIN SOLUTION(track4): Same as pop(), but use wait_for so a hung producer can't block the consumer forever.
        std::unique_lock lock(mutex_);
        if (!not_empty_.wait_for(lock, timeout, [&] { return closed_ || !items_.empty(); })) return std::nullopt;
        return take_front(lock);
        // STUB (void)timeout;
        // STUB return std::nullopt;
        // END SOLUTION
    }

    // Removes and returns everything queued right now (used to cancel work).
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

    void close() {
        {
            std::lock_guard lock(mutex_);
            closed_ = true;
        }
        not_empty_.notify_all();
        not_full_.notify_all();
    }

    bool closed() const {
        std::lock_guard lock(mutex_);
        return closed_;
    }

    std::size_t size() const {
        std::lock_guard lock(mutex_);
        return items_.size();
    }

    std::size_t capacity() const { return capacity_; }

private:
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
