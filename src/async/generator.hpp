#pragma once
// Generator<T>: a lazy sequence produced by a coroutine with co_yield.
// (C++23 has std::generator; MSVC 19.34 does not, so we write our own.)
//
//   Generator<int> naturals() { for (int i = 0;; ++i) co_yield i; }
//   for (int n : naturals() | std::views::take(3)) ...   // 0 1 2
//
// The coroutine runs only when the consumer asks for the next element, so an
// infinite generator is fine, and so is a deep search that the consumer stops
// early. Each co_yield suspends the coroutine and hands out a *pointer* to the
// yielded value: no copy, and the value stays alive while suspended (even a
// temporary: it lives until the end of the co_yield full-expression, which is
// after the coroutine resumes).

#include <coroutine>
#include <exception>
#include <iterator>
#include <memory>
#include <ranges>
#include <type_traits>
#include <utility>

namespace chess::async {

template <typename T>
class [[nodiscard]] Generator : public std::ranges::view_base {
public:
    using value_type = std::remove_cvref_t<T>;
    using reference = const value_type&;

    struct promise_type {
        const value_type* current = nullptr;
        std::exception_ptr error;

        Generator get_return_object() noexcept {
            return Generator{std::coroutine_handle<promise_type>::from_promise(*this)};
        }
        std::suspend_always initial_suspend() noexcept { return {}; }  // lazy: run on the first begin()
        std::suspend_always final_suspend() noexcept { return {}; }    // stay alive so done() can be checked

        // BEGIN SOLUTION(track5): Remember where the yielded value is and suspend (for lvalues and temporaries).
        std::suspend_always yield_value(const value_type& value) noexcept {
            current = std::addressof(value);
            return {};
        }
        std::suspend_always yield_value(value_type&& value) noexcept {
            current = std::addressof(value);
            return {};
        }
        // STUB std::suspend_always yield_value(const value_type& value) noexcept { (void)value; return {}; }
        // END SOLUTION
        void return_void() noexcept {}
        void unhandled_exception() noexcept { error = std::current_exception(); }

        // co_await makes no sense in a generator: forbid it at compile time.
        template <typename U>
        std::suspend_never await_transform(U&&) = delete;
    };

    using Handle = std::coroutine_handle<promise_type>;

    class iterator {
    public:
        using iterator_concept = std::input_iterator_tag;
        using difference_type = std::ptrdiff_t;
        using value_type = Generator::value_type;

        iterator() noexcept = default;
        explicit iterator(Handle h) noexcept : handle_(h) {}

        reference operator*() const noexcept { return *handle_.promise().current; }
        const value_type* operator->() const noexcept { return handle_.promise().current; }

        iterator& operator++() {
            advance(handle_);
            return *this;
        }
        void operator++(int) { ++*this; }

        friend bool operator==(const iterator& it, std::default_sentinel_t) noexcept {
            return !it.handle_ || it.handle_.done();
        }

    private:
        Handle handle_;
    };

    Generator() noexcept = default;
    Generator(Generator&& other) noexcept : handle_(std::exchange(other.handle_, {})) {}
    Generator& operator=(Generator&& other) noexcept {
        if (this != &other) {
            if (handle_) handle_.destroy();
            handle_ = std::exchange(other.handle_, {});
        }
        return *this;
    }
    ~Generator() {
        if (handle_) handle_.destroy();  // also fine mid-sequence: destroys the locals of the suspended body
    }

    // Starts the body and runs it to the first co_yield. Call once.
    iterator begin() {
        advance(handle_);
        return iterator{handle_};
    }
    std::default_sentinel_t end() const noexcept { return {}; }

private:
    explicit Generator(Handle h) noexcept : handle_(h) {}

    // Resumes the body until the next co_yield (or the end); rethrows what it threw.
    static void advance(Handle h) {
        // BEGIN SOLUTION(track5): Resume the body to the next co_yield (if not finished) and rethrow an exception it threw.
        if (!h || h.done()) return;
        h.resume();
        if (h.done() && h.promise().error) std::rethrow_exception(std::exchange(h.promise().error, {}));
        // STUB (void)h;
        // END SOLUTION
    }

    Handle handle_;
};

}  // namespace chess::async

