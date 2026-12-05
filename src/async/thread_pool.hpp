#pragma once
// ThreadPool: a small executor for coroutines (and plain callables).
//
//   Task<int> work(ThreadPool& pool) {
//       co_await pool.schedule();          // hop onto a pool thread
//       co_await pool.sleep_for(10ms);     // suspend without blocking a thread
//       co_return 42;
//   }
//
// - schedule() is the "thread hop": the awaiter puts the coroutine handle in
//   the pool's queue, and a worker thread resumes it.
// - sleep_for() parks the coroutine in a timer heap owned by one timer
//   thread; when the deadline passes, the coroutine is resumed on the pool.
//   It is cancellable: if the task's stop token fires first, the coroutine
//   resumes early and co_await throws OperationCancelled.
//
// Destroying the pool joins the threads. Coroutines still queued are never
// resumed (their frames are owned by their Tasks), so wait for your tasks
// before destroying the pool: structured concurrency.

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <coroutine>
#include <cstddef>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <stop_token>
#include <thread>
#include <vector>

#include "async/task.hpp"

namespace chess::async {

class ThreadPool {
public:
    explicit ThreadPool(std::size_t threads = std::thread::hardware_concurrency());
    ~ThreadPool();
    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    std::size_t size() const noexcept { return workers_.size(); }

    // Runs `fn` on a pool thread.
    void post(std::function<void()> fn);
    void post(std::coroutine_handle<> h) {
        post([h] { h.resume(); });
    }

    // True on the pool's own threads.
    bool running_in_this_pool() const noexcept;

    // `co_await pool.schedule()`: continue on a pool thread.
    auto schedule() noexcept {
        struct Awaiter {
            ThreadPool* pool;
            bool await_ready() const noexcept { return false; }
            void await_suspend(std::coroutine_handle<> h) {
                // BEGIN SOLUTION(track5): Thread hop: queue the suspended coroutine so a pool thread resumes it.
                pool->post(h);
                // STUB h.resume();
                // END SOLUTION
            }
            void await_resume() const noexcept {}
        };
        return Awaiter{this};
    }

    class SleepAwaiter;
    // `co_await pool.sleep_for(d)`: resume on the pool after `d` (or earlier,
    // throwing OperationCancelled, if the task is cancelled).
    SleepAwaiter sleep_for(std::chrono::steady_clock::duration d) noexcept;

    // Shared between a sleeping coroutine, the timer heap and the stop callback.
    // Whoever completes it first (timer or cancellation) resumes the coroutine.
    struct SleepState {
        ThreadPool* pool = nullptr;
        std::coroutine_handle<> handle;
        std::atomic<bool> claimed{false};
        std::atomic<int> phase{0};  // 0 = await_suspend still running, 1 = suspended, 2 = completed
        bool cancelled = false;     // written by the winner, before `phase` becomes 2
        void complete(bool by_cancel);
    };

private:
    struct Timer {
        std::chrono::steady_clock::time_point deadline;
        std::shared_ptr<SleepState> state;
        bool operator>(const Timer& o) const noexcept { return deadline > o.deadline; }
    };

    void worker_loop(std::stop_token stop);
    void timer_loop(std::stop_token stop);
    void add_timer(std::chrono::steady_clock::time_point deadline, std::shared_ptr<SleepState> state);

    std::mutex mutex_;
    std::condition_variable_any work_cv_;
    std::deque<std::function<void()>> work_;

    std::mutex timer_mutex_;
    std::condition_variable_any timer_cv_;
    std::priority_queue<Timer, std::vector<Timer>, std::greater<>> timers_;

    std::vector<std::jthread> workers_;
    std::jthread timer_thread_;  // last: started last, stopped first
};

class ThreadPool::SleepAwaiter {
public:
    SleepAwaiter(ThreadPool* pool, std::chrono::steady_clock::duration d) noexcept : pool_(pool), duration_(d) {}

    void set_stop_token(std::stop_token t) noexcept { token_ = std::move(t); }

    bool await_ready() const noexcept { return duration_.count() <= 0 && !token_.stop_requested(); }
    bool await_suspend(std::coroutine_handle<> h);
    void await_resume() const {
        if (state_ ? state_->cancelled : token_.stop_requested()) throw OperationCancelled();
    }

private:
    struct OnStop {
        std::shared_ptr<SleepState> state;
        void operator()() const { state->complete(true); }
    };

    ThreadPool* pool_;
    std::chrono::steady_clock::duration duration_;
    std::stop_token token_;
    std::shared_ptr<SleepState> state_;
    std::optional<std::stop_callback<OnStop>> on_stop_;
};

inline ThreadPool::SleepAwaiter ThreadPool::sleep_for(std::chrono::steady_clock::duration d) noexcept {
    return SleepAwaiter(this, d);
}

}  // namespace chess::async
