#pragma once
// when_all / when_any: run several tasks concurrently, the structured way.
//
//   std::vector<Task<int>> jobs = ...;
//   std::vector<int> all = co_await when_all(std::move(jobs));
//   auto [index, first] = co_await when_any(std::move(jobs2));
//
// Structured concurrency rules, enforced here:
// - No child outlives the parent: both functions resume the caller only
//   after *every* child has finished, even when one failed or one won.
// - Cancellation flows down: the group has its own std::stop_source, linked to
//   the parent's token. when_all cancels the siblings when a child throws;
//   when_any cancels the losers as soon as one child finishes.
// - Errors flow up: when_all rethrows the first exception; when_any returns
//   (or rethrows) the winner's result.
//
// The children start on the awaiting thread and run until their first
// suspension: put `co_await pool.schedule()` at the top of a child to make it
// run in parallel.

#include <atomic>
#include <coroutine>
#include <cstddef>
#include <exception>
#include <mutex>
#include <optional>
#include <stop_token>
#include <utility>
#include <vector>

#include "async/task.hpp"

namespace chess::async {

namespace detail {

// Counts unfinished children; the last one to finish resumes the parent.
struct JoinCounter {
    std::atomic<std::size_t> remaining{0};
    std::coroutine_handle<> parent;
};

// A child runner: starts suspended, and at the end tells the counter.
struct JoinedTask {
    struct promise_type {
        JoinCounter* counter = nullptr;
        JoinedTask get_return_object() noexcept {
            return JoinedTask{std::coroutine_handle<promise_type>::from_promise(*this)};
        }
        std::suspend_always initial_suspend() noexcept { return {}; }
        auto final_suspend() noexcept {
            struct Arrive {
                bool await_ready() noexcept { return false; }
                std::coroutine_handle<> await_suspend(std::coroutine_handle<promise_type> h) noexcept {
                    JoinCounter* c = h.promise().counter;
                    if (c->remaining.fetch_sub(1, std::memory_order_acq_rel) == 1) return c->parent;
                    return std::noop_coroutine();
                }
                void await_resume() noexcept {}
            };
            return Arrive{};
        }
        void return_void() noexcept {}
        void unhandled_exception() noexcept { std::terminate(); }  // runners catch everything
    };
    std::coroutine_handle<promise_type> handle;

    explicit JoinedTask(std::coroutine_handle<promise_type> h) noexcept : handle(h) {}
    JoinedTask(JoinedTask&& o) noexcept : handle(std::exchange(o.handle, {})) {}
    JoinedTask& operator=(JoinedTask&&) = delete;
    ~JoinedTask() {
        if (handle) handle.destroy();
    }
};

// `co_await JoinAll{children}`: starts every child, resumes when all finished.
struct JoinAll {
    std::vector<JoinedTask>& children;
    JoinCounter counter;

    bool await_ready() const noexcept { return children.empty(); }
    bool await_suspend(std::coroutine_handle<> parent) noexcept {
        counter.parent = parent;
        // One extra count for ourselves, so a child that finishes synchronously
        // cannot resume the parent while we are still starting the others.
        counter.remaining.store(children.size() + 1, std::memory_order_relaxed);
        for (auto& c : children) {
            c.handle.promise().counter = &counter;
            c.handle.resume();
        }
        // If we were last (everything finished synchronously), don't suspend.
        return counter.remaining.fetch_sub(1, std::memory_order_acq_rel) != 1;
    }
    void await_resume() const noexcept {}
};

// Runs one child with the group's token and records how it ended.
// Every parameter is a reference into the parent's frame: safe only because
// the parent waits for all children (structured concurrency).
template <typename T, typename OnDone>
JoinedTask run_child(Task<T>& task, std::stop_token token, OnDone& on_done, std::size_t index) {
    task.set_stop_token(std::move(token));
    try {
        on_done(index, co_await std::move(task), nullptr);
    } catch (...) {
        on_done(index, T{}, std::current_exception());
    }
}

}  // namespace detail

// Awaits all tasks; returns their values in order, or rethrows the first
// exception (after cancelling and waiting for the others).
// T must be default-constructible (keeps the code short).
template <typename T>
Task<std::vector<T>> when_all(std::vector<Task<T>> tasks) {
    const std::stop_token parent_token = co_await get_stop_token;
    std::stop_source group;
    std::stop_callback forward(parent_token, [&group] { group.request_stop(); });

    std::vector<T> results(tasks.size());
    std::mutex mutex;
    std::exception_ptr first_error;
    auto on_done = [&](std::size_t i, T value, std::exception_ptr error) {
        // BEGIN SOLUTION(track5): Store the value; on the first error remember it and cancel the siblings.
        if (!error) {
            results[i] = std::move(value);  // each child writes its own slot: no lock needed
            return;
        }
        std::lock_guard lock(mutex);
        if (!first_error) {
            first_error = error;
            group.request_stop();
        }
        // STUB (void)i; (void)value; (void)error;
        // END SOLUTION
    };

    std::vector<detail::JoinedTask> children;
    children.reserve(tasks.size());
    for (std::size_t i = 0; i < tasks.size(); ++i) children.push_back(detail::run_child(tasks[i], group.get_token(), on_done, i));
    co_await detail::JoinAll{children, {}};

    if (first_error) std::rethrow_exception(first_error);
    co_return results;
}

// Awaits the first task to finish; cancels the rest and waits for them.
// Returns the winner's index and value, or rethrows the winner's exception.
template <typename T>
Task<std::pair<std::size_t, T>> when_any(std::vector<Task<T>> tasks) {
    const std::stop_token parent_token = co_await get_stop_token;
    std::stop_source group;
    std::stop_callback forward(parent_token, [&group] { group.request_stop(); });

    std::atomic<bool> decided{false};
    std::size_t winner = 0;
    std::optional<T> value;
    std::exception_ptr error;
    auto on_done = [&](std::size_t i, T v, std::exception_ptr e) {
        // BEGIN SOLUTION(track5): The first child to finish wins: record its result and cancel the others.
        if (decided.exchange(true)) return;  // somebody else won
        winner = i;
        if (e) error = e;
        else value.emplace(std::move(v));
        group.request_stop();
        // STUB (void)i; (void)v; (void)e;
        // END SOLUTION
    };

    std::vector<detail::JoinedTask> children;
    children.reserve(tasks.size());
    for (std::size_t i = 0; i < tasks.size(); ++i) children.push_back(detail::run_child(tasks[i], group.get_token(), on_done, i));
    co_await detail::JoinAll{children, {}};

    if (error) std::rethrow_exception(error);
    if (!value) throw std::logic_error("when_any of no tasks");
    co_return std::pair<std::size_t, T>{winner, std::move(*value)};
}

}  // namespace chess::async
