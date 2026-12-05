#include "async/thread_pool.hpp"

namespace chess::async {

namespace {
thread_local const ThreadPool* current_pool = nullptr;
}

ThreadPool::ThreadPool(std::size_t threads) {
    if (threads == 0) threads = 1;
    workers_.reserve(threads);
    for (std::size_t i = 0; i < threads; ++i) workers_.emplace_back([this](std::stop_token stop) { worker_loop(stop); });
    timer_thread_ = std::jthread([this](std::stop_token stop) { timer_loop(stop); });
}

ThreadPool::~ThreadPool() {
    // The timer thread first: it posts to the workers, never the other way round.
    timer_thread_.request_stop();
    if (timer_thread_.joinable()) timer_thread_.join();
    for (auto& w : workers_) w.request_stop();
    workers_.clear();  // joins
}

bool ThreadPool::running_in_this_pool() const noexcept { return current_pool == this; }

void ThreadPool::post(std::function<void()> fn) {
    {
        std::lock_guard lock(mutex_);
        work_.push_back(std::move(fn));
    }
    work_cv_.notify_one();
}

void ThreadPool::worker_loop(std::stop_token stop) {
    current_pool = this;
    for (;;) {
        std::function<void()> fn;
        {
            std::unique_lock lock(mutex_);
            // condition_variable_any + stop_token: the wait also ends when the
            // jthread is asked to stop, with no extra "closed" flag.
            work_cv_.wait(lock, stop, [&] { return !work_.empty(); });
            if (work_.empty()) return;  // stop requested
            fn = std::move(work_.front());
            work_.pop_front();
        }
        fn();  // an exception escaping here ends the program (std::terminate), on purpose
    }
}

void ThreadPool::add_timer(std::chrono::steady_clock::time_point deadline, std::shared_ptr<SleepState> state) {
    {
        std::lock_guard lock(timer_mutex_);
        timers_.push({deadline, std::move(state)});
    }
    timer_cv_.notify_one();
}

void ThreadPool::timer_loop(std::stop_token stop) {
    std::unique_lock lock(timer_mutex_);
    while (!stop.stop_requested()) {
        if (timers_.empty()) {
            timer_cv_.wait(lock, stop, [&] { return !timers_.empty(); });
            continue;
        }
        const auto deadline = timers_.top().deadline;
        if (std::chrono::steady_clock::now() >= deadline) {
            auto state = timers_.top().state;
            timers_.pop();
            lock.unlock();  // never run other code while holding our lock
            state->complete(false);
            lock.lock();
            continue;
        }
        // Wake at the deadline, or earlier if a sooner timer was added.
        timer_cv_.wait_until(lock, stop, deadline, [&] { return timers_.top().deadline < deadline; });
    }
}

void ThreadPool::SleepState::complete(bool by_cancel) {
    // BEGIN SOLUTION(track5): Let only the first completer (timer or stop callback) win; resume on the pool only if await_suspend has finished.
    if (claimed.exchange(true)) return;  // the other one was first
    cancelled = by_cancel;
    // If await_suspend is still running (phase 0) it will see phase 2 and
    // resume the coroutine itself by returning false.
    if (phase.exchange(2) == 1) pool->post(handle);
    // STUB (void)by_cancel;
    // END SOLUTION
}

bool ThreadPool::SleepAwaiter::await_suspend(std::coroutine_handle<> h) {
    if (token_.stop_requested()) return false;  // don't suspend; await_resume throws
    // BEGIN SOLUTION(track5): Arm the timer and the stop callback, then publish "suspended"; return false if one of them already completed.
    state_ = std::make_shared<SleepState>();
    state_->pool = pool_;
    state_->handle = h;
    pool_->add_timer(std::chrono::steady_clock::now() + duration_, state_);
    if (token_.stop_possible()) on_stop_.emplace(token_, OnStop{state_});  // may run OnStop right here
    // From the moment this succeeds another thread may resume (and destroy)
    // us, so it must be the very last thing we touch.
    int expected = 0;
    return state_->phase.compare_exchange_strong(expected, 1);
    // STUB (void)h;
    // STUB return false;
    // END SOLUTION
}

}  // namespace chess::async
