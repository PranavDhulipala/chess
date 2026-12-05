#pragma once
// A bounded pool of connections (or any expensive, single-threaded resource).
//
//   ConnectionPool<SqliteRepository> pool(factory, 4);
//   auto lease = pool.acquire(500ms);      // Result<Lease>
//   if (lease) (*lease)->add_game(game);   // the connection is ours ...
//                                          // ... until the lease is destroyed
//
// - At most `max_size` connections exist. They are created lazily, by the
//   factory, *outside* the lock (opening a connection is slow; holding the
//   mutex meanwhile would block every other thread, even ones that could
//   take an idle connection).
// - acquire() waits for a free connection up to a timeout and then fails
//   with ErrorCode::Timeout: a full pool is backpressure, not a hang.
// - A Lease returns its connection in its destructor (RAII), or drops it with
//   discard() if the connection is broken.
// - The pool must outlive every Lease.

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include "storage/error.hpp"

namespace chess::storage {

template <typename Conn>
class ConnectionPool {
public:
    using Factory = std::function<Result<std::unique_ptr<Conn>>()>;

    class Lease {
    public:
        Lease(Lease&& other) noexcept
            : pool_(std::exchange(other.pool_, nullptr)), conn_(std::move(other.conn_)) {}
        Lease& operator=(Lease&&) = delete;
        Lease(const Lease&) = delete;
        Lease& operator=(const Lease&) = delete;
        ~Lease() {
            if (pool_ && conn_) pool_->release(std::move(conn_));
        }

        Conn& operator*() const { return *conn_; }
        Conn* operator->() const { return conn_.get(); }

        // The connection is broken: close it instead of returning it.
        void discard() {
            if (pool_ && conn_) {
                conn_.reset();
                pool_->forget_one();
            }
            pool_ = nullptr;
        }

    private:
        friend class ConnectionPool;
        Lease(ConnectionPool* pool, std::unique_ptr<Conn> conn) : pool_(pool), conn_(std::move(conn)) {}
        ConnectionPool* pool_;
        std::unique_ptr<Conn> conn_;
    };

    ConnectionPool(Factory factory, std::size_t max_size)
        : factory_(std::move(factory)), max_size_(max_size == 0 ? 1 : max_size) {}
    ConnectionPool(const ConnectionPool&) = delete;
    ConnectionPool& operator=(const ConnectionPool&) = delete;

    Result<Lease> acquire(std::chrono::milliseconds timeout) {
        // BEGIN SOLUTION(track12): Wait (with a predicate and the timeout) until a connection is idle or we may open one. Take an idle one, or reserve a slot (open_++) and create it outside the lock, giving the slot back if the factory fails.
        std::unique_lock lock(mutex_);
        const bool ready = available_.wait_for(lock, timeout, [&] { return !idle_.empty() || open_ < max_size_; });
        if (!ready) return fail(ErrorCode::Timeout, "no free connection in the pool");
        if (!idle_.empty()) {
            auto conn = std::move(idle_.back());
            idle_.pop_back();
            return Lease(this, std::move(conn));
        }
        ++open_;  // reserve the slot, then create without holding the lock
        lock.unlock();
        auto conn = factory_();
        if (!conn) {
            forget_one();
            return std::unexpected(conn.error());
        }
        return Lease(this, std::move(*conn));
        // STUB (void)timeout;
        // STUB return not_implemented();
        // END SOLUTION
    }

    std::size_t max_size() const { return max_size_; }
    std::size_t open_count() const {
        std::scoped_lock lock(mutex_);
        return open_;
    }
    std::size_t idle_count() const {
        std::scoped_lock lock(mutex_);
        return idle_.size();
    }

private:
    void release(std::unique_ptr<Conn> conn) {
        {
            std::scoped_lock lock(mutex_);
            idle_.push_back(std::move(conn));
        }
        available_.notify_one();
    }

    void forget_one() {
        {
            std::scoped_lock lock(mutex_);
            --open_;
        }
        available_.notify_one();
    }

    Factory factory_;
    const std::size_t max_size_;
    mutable std::mutex mutex_;
    std::condition_variable available_;
    std::vector<std::unique_ptr<Conn>> idle_;  // LIFO: the warmest connection is reused first
    std::size_t open_ = 0;                     // idle + leased + being created
};

}  // namespace chess::storage
