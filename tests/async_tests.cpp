// Track 5 tests, part 1: hand-written coroutines. Task<T> (symmetric
// transfer, exceptions, cancellation), Generator<T>, the thread pool's
// schedule()/sleep_for() awaitables, when_all and when_any.

#include <atomic>
#include <chrono>
#include <ranges>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "async/generator.hpp"
#include "async/move_walk.hpp"
#include "async/task.hpp"
#include "async/thread_pool.hpp"
#include "async/when_all.hpp"
#include "core/notation.hpp"

using namespace chess;
using namespace chess::async;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

// ---------------------------------------------------------------------------
// Task<T>

namespace {

Task<int> forty_two() { co_return 42; }

Task<int> add_one(Task<int> inner) { co_return co_await std::move(inner) + 1; }

Task<void> throws_logic_error() {
    throw std::logic_error("boom");
    co_return;
}

Task<std::string> catches(Task<void> inner) {
    try {
        co_await std::move(inner);
    } catch (const std::logic_error& e) {
        co_return std::string("caught ") + e.what();
    }
    co_return "nothing thrown";
}

Task<int> count_down(int n) {
    if (n == 0) co_return 0;
    co_return co_await count_down(n - 1) + 1;
}

Task<long long> sum_in_a_loop(int n) {
    long long total = 0;
    for (int i = 0; i < n; ++i) total += co_await forty_two();
    co_return total;
}

}  // namespace

TEST(Task, IsLazyUntilAwaited) {
    bool started = false;
    auto make = [&]() -> Task<int> {
        started = true;
        co_return 1;
    };
    Task<int> t = make();
    EXPECT_FALSE(started);  // nothing ran yet
    EXPECT_EQ(sync_wait(std::move(t)), 1);
    EXPECT_TRUE(started);
}

TEST(Task, ValuesFlowThroughNestedAwaits) {
    EXPECT_EQ(sync_wait(forty_two()), 42);
    EXPECT_EQ(sync_wait(add_one(add_one(forty_two()))), 44);
    EXPECT_EQ(sync_wait(count_down(100)), 100);
}

TEST(Task, ExceptionsPropagateToTheAwaiter) {
    EXPECT_EQ(sync_wait(catches(throws_logic_error())), "caught boom");
    EXPECT_THROW(sync_wait(throws_logic_error()), std::logic_error);
}

TEST(Task, SymmetricTransferDoesNotGrowTheStack) {
    // A million synchronously-completing co_awaits in a loop. Without
    // symmetric transfer each one nests a resume() call and the stack overflows.
#if defined(__SANITIZE_ADDRESS__)
    // GCC only turns symmetric transfer into a tail call when optimizing, and
    // ASan instrumentation prevents that tail call: the stack grows anyway.
    GTEST_SKIP() << "symmetric transfer needs a tail call, which ASan builds don't make";
#endif
    EXPECT_EQ(sync_wait(sum_in_a_loop(1'000'000)), 42'000'000LL);
}

TEST(Task, MoveOnlyResultsAndDestroyingUnstartedTasks) {
    auto make = []() -> Task<std::unique_ptr<int>> { co_return std::make_unique<int>(7); };
    auto p = sync_wait(make());
    EXPECT_EQ(*p, 7);
    { Task<int> never_awaited = forty_two(); }  // frame destroyed, no leak (run under ASan)
}

TEST(Task, StopTokenFlowsFromParentToChild) {
    std::stop_source source;
    auto child = []() -> Task<bool> {
        auto token = co_await get_stop_token;
        co_return token.stop_requested();
    };
    auto parent = [&]() -> Task<bool> { co_return co_await child(); };
    EXPECT_FALSE(sync_wait(parent(), source.get_token()));
    source.request_stop();
    EXPECT_TRUE(sync_wait(parent(), source.get_token()));
}

// ---------------------------------------------------------------------------
// Generator<T>

namespace {
Generator<int> naturals() {
    for (int i = 0;; ++i) co_yield i;
}
Generator<int> fails_after(int n) {
    for (int i = 0; i < n; ++i) co_yield i;
    throw std::runtime_error("generator failed");
}
}  // namespace

TEST(Generator, InfiniteSequenceIsLazyAndWorksWithRanges) {
    std::vector<int> got;
    for (int v : naturals() | std::views::filter([](int x) { return x % 2 == 0; }) | std::views::take(4)) got.push_back(v);
    EXPECT_EQ(got, (std::vector<int>{0, 2, 4, 6}));
}

TEST(Generator, ExceptionsReachTheConsumer) {
    int seen = 0;
    auto run = [&] {
        for (int v : fails_after(3)) seen += v + 1;
    };
    EXPECT_THROW(run(), std::runtime_error);
    EXPECT_EQ(seen, 1 + 2 + 3);
}

TEST(Generator, LegalMovesAndLazyPerft) {
    int n = 0;
    for (const Move& m : legal_moves(Position::start())) {
        (void)m;
        ++n;
    }
    EXPECT_EQ(n, 20);

    // Perft from the start position: 20, 400, 8902.
    for (auto [depth, expected] : {std::pair{1, 20}, {2, 400}, {3, 8902}}) {
        long count = 0;
        for (const auto& line : move_sequences(Position::start(), depth)) {
            EXPECT_EQ(static_cast<int>(line.size()), depth);
            ++count;
        }
        EXPECT_EQ(count, expected) << "depth " << depth;
    }

    // Lazy: take the first line of a deep walk without walking the tree.
    auto deep = move_sequences(Position::start(), 6);
    const auto first = *deep.begin();
    EXPECT_EQ(first.size(), std::size_t{6});
}

// ---------------------------------------------------------------------------
// ThreadPool: schedule() and sleep_for()

TEST(ThreadPool, ScheduleHopsOntoAPoolThread) {
    ThreadPool pool(2);
    const auto caller = std::this_thread::get_id();
    auto task = [&]() -> Task<bool> {
        co_await pool.schedule();
        co_return pool.running_in_this_pool() && std::this_thread::get_id() != caller;
    };
    EXPECT_TRUE(sync_wait(task()));
}

TEST(ThreadPool, SleepForWaitsWithoutBlockingAThread) {
    ThreadPool pool(1);  // one thread, several sleepers: they must not block it
    auto sleeper = [&](std::chrono::milliseconds d) -> Task<int> {
        co_await pool.schedule();
        co_await pool.sleep_for(d);
        co_return static_cast<int>(d.count());
    };
    std::vector<Task<int>> tasks;
    for (int i = 0; i < 5; ++i) tasks.push_back(sleeper(50ms));
    const auto t0 = Clock::now();
    const auto results = sync_wait(when_all(std::move(tasks)));
    const auto took = Clock::now() - t0;
    EXPECT_EQ(results, (std::vector<int>(5, 50)));
    EXPECT_GE(took, 45ms);
    EXPECT_LT(took, 200ms);  // concurrently, not 5 x 50 ms
}

TEST(ThreadPool, CancellingASleepWakesItEarlyWithAnException) {
    ThreadPool pool(2);
    std::stop_source source;
    auto sleeper = [&]() -> Task<void> {
        co_await pool.schedule();
        co_await pool.sleep_for(10s);
    };
    std::jthread canceller([&] {
        std::this_thread::sleep_for(30ms);
        source.request_stop();
    });
    const auto t0 = Clock::now();
    EXPECT_THROW(sync_wait(sleeper(), source.get_token()), OperationCancelled);
    EXPECT_LT(Clock::now() - t0, 2s);

    // Already cancelled: throws without sleeping at all.
    EXPECT_THROW(sync_wait(sleeper(), source.get_token()), OperationCancelled);
}

TEST(ThreadPool, ManySleepsRacingWithCancellationLoseNothing) {
    // Timer expiry and cancellation race on purpose: each sleep must resume
    // exactly once (a double resume crashes, a lost one hangs).
    ThreadPool pool(4);
    for (int round = 0; round < 20; ++round) {
        std::stop_source source;
        std::atomic<int> finished = 0;
        auto sleeper = [&](int us) -> Task<int> {
            co_await pool.schedule();
            try {
                co_await pool.sleep_for(std::chrono::microseconds(us));
            } catch (const OperationCancelled&) {
            }
            ++finished;
            co_return 0;
        };
        std::vector<Task<int>> tasks;
        for (int i = 0; i < 50; ++i) tasks.push_back(sleeper(i * 20));
        std::jthread canceller([&] {
            std::this_thread::sleep_for(500us);
            source.request_stop();
        });
        sync_wait(when_all(std::move(tasks)), source.get_token());
        EXPECT_EQ(finished.load(), 50);
    }
}

// ---------------------------------------------------------------------------
// when_all / when_any

TEST(WhenAll, RunsChildrenInParallelAndKeepsOrder) {
    ThreadPool pool(4);
    std::atomic<int> concurrent = 0, peak = 0;
    auto job = [&](int i) -> Task<int> {
        co_await pool.schedule();
        const int now = ++concurrent;
        int expected = peak.load();
        while (now > expected && !peak.compare_exchange_weak(expected, now)) {
        }
        std::this_thread::sleep_for(20ms);  // real blocking work
        --concurrent;
        co_return i * i;
    };
    std::vector<Task<int>> tasks;
    for (int i = 0; i < 4; ++i) tasks.push_back(job(i));
    EXPECT_EQ(sync_wait(when_all(std::move(tasks))), (std::vector<int>{0, 1, 4, 9}));
    EXPECT_GE(peak.load(), 2);
}

TEST(WhenAll, FirstErrorCancelsSiblingsAndIsRethrown) {
    ThreadPool pool(2);
    std::atomic<int> cancelled = 0;
    auto slow = [&]() -> Task<int> {
        co_await pool.schedule();
        try {
            co_await pool.sleep_for(10s);
        } catch (const OperationCancelled&) {
            ++cancelled;
            throw;
        }
        co_return 1;
    };
    auto failing = [&]() -> Task<int> {
        co_await pool.schedule();
        co_await pool.sleep_for(20ms);
        if (pool.size() > 0) throw std::runtime_error("child failed");
        co_return 0;
    };
    std::vector<Task<int>> tasks;
    tasks.push_back(slow());
    tasks.push_back(failing());
    tasks.push_back(slow());
    const auto t0 = Clock::now();
    EXPECT_THROW(sync_wait(when_all(std::move(tasks))), std::runtime_error);
    EXPECT_LT(Clock::now() - t0, 2s);
    EXPECT_EQ(cancelled.load(), 2);  // both siblings were cancelled *and* waited for
}

TEST(WhenAny, FirstFinisherWinsAndTheRestAreCancelled) {
    ThreadPool pool(2);
    std::atomic<int> cancelled = 0;
    auto after = [&](std::chrono::milliseconds d, int value) -> Task<int> {
        co_await pool.schedule();
        try {
            co_await pool.sleep_for(d);
        } catch (const OperationCancelled&) {
            ++cancelled;
            throw;
        }
        co_return value;
    };
    std::vector<Task<int>> tasks;
    tasks.push_back(after(5s, 1));
    tasks.push_back(after(20ms, 2));
    tasks.push_back(after(5s, 3));
    const auto t0 = Clock::now();
    const auto [index, value] = sync_wait(when_any(std::move(tasks)));
    EXPECT_EQ(index, std::size_t{1});
    EXPECT_EQ(value, 2);
    EXPECT_LT(Clock::now() - t0, 2s);
    EXPECT_EQ(cancelled.load(), 2);
}

TEST(WhenAny, ParentCancellationReachesEveryChild) {
    ThreadPool pool(2);
    std::stop_source source;
    auto forever = [&]() -> Task<int> {
        co_await pool.schedule();
        co_await pool.sleep_for(10s);
        co_return 0;
    };
    std::vector<Task<int>> tasks;
    tasks.push_back(forever());
    tasks.push_back(forever());
    std::jthread canceller([&] {
        std::this_thread::sleep_for(30ms);
        source.request_stop();
    });
    const auto t0 = Clock::now();
    EXPECT_THROW(sync_wait(when_any(std::move(tasks)), source.get_token()), OperationCancelled);
    EXPECT_LT(Clock::now() - t0, 2s);
}
