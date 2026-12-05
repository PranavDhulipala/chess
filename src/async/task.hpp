#pragma once
// Task<T>: a lazy coroutine that produces one T (or throws), written from
// scratch so you can see every moving part of C++20 coroutines.
//
//   Task<int> answer() { co_return 42; }
//   Task<int> twice() { int a = co_await answer(); co_return 2 * a; }
//   int x = sync_wait(twice());   // 84
//
// Design choices (the same ones cppcoro, folly::coro and std::execution make):
//
// - **Lazy**: the body does not run until somebody co_awaits the task. So a
//   task can never finish before its continuation is known, and there is no
//   race between "child finished" and "parent started waiting".
// - **Symmetric transfer**: await_suspend and final_suspend return the next
//   coroutine_handle to run instead of calling resume(). The compiler turns
//   that into a tail call, so a loop of a million co_awaits of tasks that
//   finish synchronously does not grow the stack.
// - **Exceptions** thrown in the body are caught by unhandled_exception(),
//   stored as std::exception_ptr and rethrown in the awaiting coroutine.
// - **Cancellation** is cooperative, with std::stop_token. Each task carries a
//   token; co_awaiting a child task hands it the parent's token (cancellation
//   flows parent -> child), and any awaitable with set_stop_token() (timers,
//   when_all) gets it too. Inside a task: `auto t = co_await get_stop_token;`.
// - The Task object **owns** the coroutine frame and destroys it.

#include <atomic>
#include <condition_variable>
#include <coroutine>
#include <exception>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <type_traits>
#include <utility>
#include <variant>

namespace chess::async {

// Thrown by cancellable awaitables when their stop token fired.
class OperationCancelled : public std::runtime_error {
public:
    OperationCancelled() : std::runtime_error("operation cancelled") {}
};

// `co_await get_stop_token` inside a Task returns that task's stop token.
struct GetStopToken {};
inline constexpr GetStopToken get_stop_token{};

template <typename T = void>
class Task;

namespace detail {

class TaskPromiseBase {
public:
    // Lazy start: the body runs only when the task is awaited.
    std::suspend_always initial_suspend() noexcept { return {}; }

    // When the body finishes, jump straight to whoever awaited us.
    struct FinalAwaiter {
        bool await_ready() noexcept { return false; }
        template <typename Promise>
        std::coroutine_handle<> await_suspend(std::coroutine_handle<Promise> h) noexcept {
            // BEGIN SOLUTION(track5): Symmetric transfer: return the awaiting coroutine (or a no-op one) instead of calling resume().
            auto next = h.promise().continuation_;
            return next ? next : std::noop_coroutine();
            // STUB (void)h;
            // STUB return std::noop_coroutine();
            // END SOLUTION
        }
        void await_resume() noexcept {}
    };
    FinalAwaiter final_suspend() noexcept { return {}; }

    void set_continuation(std::coroutine_handle<> c) noexcept { continuation_ = c; }
    void set_stop_token(std::stop_token t) noexcept { stop_token_ = std::move(t); }
    const std::stop_token& stop_token() const noexcept { return stop_token_; }

    // Every co_await in a task body passes through here. We use it to give
    // the stop token to anything that can be cancelled.
    template <typename Awaitable>
    Awaitable&& await_transform(Awaitable&& a) noexcept {
        // BEGIN SOLUTION(track5): Pass this task's stop token to awaitables that accept one (child tasks, timers, when_all).
        if constexpr (requires { a.set_stop_token(stop_token_); }) a.set_stop_token(stop_token_);
        // END SOLUTION
        return std::forward<Awaitable>(a);
    }
    auto await_transform(GetStopToken) noexcept {
        struct Ready {
            std::stop_token token;
            bool await_ready() const noexcept { return true; }
            void await_suspend(std::coroutine_handle<>) const noexcept {}
            std::stop_token await_resume() const noexcept { return token; }
        };
        return Ready{stop_token_};
    }

private:
    std::coroutine_handle<> continuation_;
    std::stop_token stop_token_;
};

template <typename T>
class TaskPromise final : public TaskPromiseBase {
public:
    Task<T> get_return_object() noexcept;

    template <typename U = T>
        requires std::is_convertible_v<U&&, T>
    void return_value(U&& value) {
        result_.template emplace<1>(std::forward<U>(value));
    }
    void unhandled_exception() noexcept { result_.template emplace<2>(std::current_exception()); }

    T take_result() {
        if (result_.index() == 2) std::rethrow_exception(std::get<2>(result_));
        return std::move(std::get<1>(result_));
    }

private:
    std::variant<std::monostate, T, std::exception_ptr> result_;
};

template <>
class TaskPromise<void> final : public TaskPromiseBase {
public:
    Task<void> get_return_object() noexcept;
    void return_void() noexcept {}
    void unhandled_exception() noexcept { error_ = std::current_exception(); }
    void take_result() {
        if (error_) std::rethrow_exception(error_);
    }

private:
    std::exception_ptr error_;
};

}  // namespace detail

template <typename T>
class [[nodiscard]] Task {
public:
    using promise_type = detail::TaskPromise<T>;
    using Handle = std::coroutine_handle<promise_type>;
    using value_type = T;

    Task() noexcept = default;
    explicit Task(Handle h) noexcept : handle_(h) {}
    Task(Task&& other) noexcept : handle_(std::exchange(other.handle_, {})) {}
    Task& operator=(Task&& other) noexcept {
        if (this != &other) {
            if (handle_) handle_.destroy();
            handle_ = std::exchange(other.handle_, {});
        }
        return *this;
    }
    Task(const Task&) = delete;
    Task& operator=(const Task&) = delete;
    ~Task() {
        if (handle_) handle_.destroy();
    }

    bool valid() const noexcept { return static_cast<bool>(handle_); }

    // Gives the task a stop token, unless it already has one (an explicit
    // token wins over the one inherited from the awaiting task).
    void set_stop_token(std::stop_token t) noexcept {
        if (handle_ && !handle_.promise().stop_token().stop_possible()) handle_.promise().set_stop_token(std::move(t));
    }

    struct Awaiter {
        Handle handle;
        bool await_ready() const noexcept { return !handle || handle.done(); }
        std::coroutine_handle<> await_suspend(std::coroutine_handle<> awaiting) noexcept {
            // BEGIN SOLUTION(track5): Remember who to resume when we finish, then start the task by returning its handle (symmetric transfer).
            handle.promise().set_continuation(awaiting);
            return handle;
            // STUB return awaiting;  // resumes the awaiter at once: the task never runs
            // END SOLUTION
        }
        T await_resume() {
            if (!handle) throw std::logic_error("co_await on an empty Task");
            return handle.promise().take_result();
        }
    };
    // Only rvalues: `co_await std::move(t)` or `co_await make_task()`. A task
    // is awaited once.
    Awaiter operator co_await() && noexcept { return Awaiter{handle_}; }

private:
    Handle handle_;
};

namespace detail {
template <typename T>
Task<T> TaskPromise<T>::get_return_object() noexcept {
    return Task<T>(std::coroutine_handle<TaskPromise<T>>::from_promise(*this));
}
inline Task<void> TaskPromise<void>::get_return_object() noexcept {
    return Task<void>(std::coroutine_handle<TaskPromise<void>>::from_promise(*this));
}

// A one-shot event a thread can block on. notify() holds the lock while it
// signals, so the waiter cannot return (and destroy the event) in between.
class Event {
public:
    void set() {
        std::lock_guard lock(mutex_);
        set_ = true;
        cv_.notify_all();
    }
    void wait() {
        std::unique_lock lock(mutex_);
        cv_.wait(lock, [&] { return set_; });
    }

private:
    std::mutex mutex_;
    std::condition_variable cv_;
    bool set_ = false;
};

// The coroutine sync_wait runs: awaits the task, then signals the event.
struct SyncWaitRunner {
    struct promise_type {
        Event* event = nullptr;
        SyncWaitRunner get_return_object() noexcept {
            return SyncWaitRunner{std::coroutine_handle<promise_type>::from_promise(*this)};
        }
        std::suspend_always initial_suspend() noexcept { return {}; }
        auto final_suspend() noexcept {
            struct Signal {
                bool await_ready() noexcept { return false; }
                void await_suspend(std::coroutine_handle<promise_type> h) noexcept { h.promise().event->set(); }
                void await_resume() noexcept {}
            };
            return Signal{};
        }
        void return_void() noexcept {}
        void unhandled_exception() noexcept { std::terminate(); }  // the body catches everything
    };
    std::coroutine_handle<promise_type> handle;
    SyncWaitRunner(SyncWaitRunner&& o) noexcept : handle(std::exchange(o.handle, {})) {}
    explicit SyncWaitRunner(std::coroutine_handle<promise_type> h) noexcept : handle(h) {}
    ~SyncWaitRunner() {
        if (handle) handle.destroy();
    }
};

// Parameters are references: safe only because sync_wait blocks until this
// coroutine has finished (see the dangling-reference lab in track 5).
template <typename T>
SyncWaitRunner run_sync_wait(Task<T>& task, std::optional<std::conditional_t<std::is_void_v<T>, std::monostate, T>>& out,
                             std::exception_ptr& error) {
    try {
        if constexpr (std::is_void_v<T>) {
            co_await std::move(task);
            out.emplace();
        } else {
            out.emplace(co_await std::move(task));
        }
    } catch (...) {
        error = std::current_exception();
    }
}
}  // namespace detail

// Runs `task` and blocks the calling thread until it finishes; returns its
// value or rethrows its exception. The bridge from normal code into coroutines
// (main(), tests). Never call it from a thread the task needs to make progress!
template <typename T>
T sync_wait(Task<T> task, std::stop_token token = {}) {
    task.set_stop_token(std::move(token));
    std::optional<std::conditional_t<std::is_void_v<T>, std::monostate, T>> out;
    std::exception_ptr error;
    detail::Event done;
    auto runner = detail::run_sync_wait(task, out, error);
    runner.handle.promise().event = &done;
    runner.handle.resume();
    done.wait();
    if (error) std::rethrow_exception(error);
    if constexpr (!std::is_void_v<T>) return std::move(*out);
}

}  // namespace chess::async
