// Track 5 tests, part 2: Asio. A few learning tests for the Asio building
// blocks (strands, timers, co_spawn, racing with ||), then AsioUciEngine run
// through the *same* behaviour tests as UciEngine in engine_tests.cpp. The
// Stockfish tests run only when CHESSCPP_STOCKFISH points to Stockfish.

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif

#include <asio/as_tuple.hpp>
#include <asio/co_spawn.hpp>
#include <asio/experimental/awaitable_operators.hpp>
#include <asio/io_context.hpp>
#include <asio/post.hpp>
#include <asio/steady_timer.hpp>
#include <asio/strand.hpp>
#include <asio/use_awaitable.hpp>
#include <asio/use_future.hpp>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "async/asio_uci_engine.hpp"
#include "core/position.hpp"

using namespace chess;
using namespace chess::async;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

namespace {

std::optional<std::filesystem::path> stockfish_path() {
    const char* p = std::getenv("CHESSCPP_STOCKFISH");
    if (!p || !*p || !std::filesystem::exists(p)) return std::nullopt;
    return std::filesystem::path(p);
}

template <typename T>
bool ready_within(std::future<T>& f, std::chrono::milliseconds t) {
    return f.wait_for(t) == std::future_status::ready;
}

}  // namespace

// ---------------------------------------------------------------------------
// Asio building blocks

TEST(Asio, AStrandSerialisesHandlersAcrossThreads) {
    asio::io_context io;
    auto strand = asio::make_strand(io);
    int counter = 0;  // not atomic: the strand is the only thing protecting it
    for (int i = 0; i < 10'000; ++i) asio::post(strand, [&] { ++counter; });
    {
        std::vector<std::jthread> threads;
        for (int t = 0; t < 4; ++t) threads.emplace_back([&] { io.run(); });
    }
    EXPECT_EQ(counter, 10'000);
}

TEST(Asio, CoSpawnTimerAndRaceWithOr) {
    using namespace asio::experimental::awaitable_operators;
    asio::io_context io;
    auto body = []() -> asio::awaitable<int> {
        auto ex = co_await asio::this_coro::executor;
        asio::steady_timer fast(ex, 20ms), slow(ex, 10s);
        const auto t0 = Clock::now();
        // Whichever finishes first wins; the other is cancelled (not leaked).
        auto winner = co_await (fast.async_wait(asio::use_awaitable) || slow.async_wait(asio::use_awaitable));
        EXPECT_LT(Clock::now() - t0, 2s);
        co_return static_cast<int>(winner.index());
    };
    auto f = asio::co_spawn(io, body(), asio::use_future);
    io.run();  // returns once nothing is left: proves the slow timer was cancelled
    EXPECT_EQ(f.get(), 0);
}

// ---------------------------------------------------------------------------
// AsioUciEngine: the same behaviour tests as UciEngine (engine_tests.cpp)

TEST(AsioEngine, SpawningAMissingProgramFailsCleanly) {
    auto engine = AsioUciEngine::start({.exe = "this-program-does-not-exist-12345"});
    EXPECT_FALSE(engine.has_value());
}

TEST(AsioStockfish, HandshakeSearchMultipvMate) {
    const auto exe = stockfish_path();
    if (!exe) GTEST_SKIP() << "set CHESSCPP_STOCKFISH to run this test";
    auto engine = AsioUciEngine::start({.exe = *exe});
    ASSERT_TRUE(engine.has_value()) << engine.error();
    EXPECT_TRUE((*engine)->name().starts_with("Stockfish"));

    auto best = (*engine)->search({.fen = std::string(StartFen), .movetime = 100ms});
    ASSERT_TRUE(ready_within(best, 5000ms));
    EXPECT_FALSE(best.get().bestmove.empty());

    auto multi = (*engine)->search({.fen = std::string(StartFen), .movetime = 200ms, .multipv = 5});
    ASSERT_TRUE(ready_within(multi, 5000ms));
    EXPECT_EQ(multi.get().lines.size(), std::size_t{5});

    // White mates in one with Qb8#.
    auto mate = (*engine)->search({.fen = "7k/8/6K1/8/8/8/8/1Q6 w - - 0 1", .movetime = 100ms});
    ASSERT_TRUE(ready_within(mate, 5000ms));
    const auto m = mate.get();
    EXPECT_EQ(m.bestmove, std::string("b1b8"));
    EXPECT_TRUE(m.score() == Score::mate(1));
}

TEST(AsioStockfish, InvalidPositionsAreRefusedNotSent) {
    const auto exe = stockfish_path();
    if (!exe) GTEST_SKIP() << "set CHESSCPP_STOCKFISH to run this test";
    auto engine = AsioUciEngine::start({.exe = *exe});
    ASSERT_TRUE(engine.has_value()) << engine.error();
    auto f = (*engine)->search({.fen = "4k3/8/8/8/8/8/8/4KR2 w - - 0 1"});  // legal, control
    auto bad = (*engine)->search({.fen = "4k3/4R3/8/8/8/8/8/4K3 w - - 0 1"});  // side not to move in check
    ASSERT_TRUE(ready_within(f, 5000ms));
    ASSERT_TRUE(ready_within(bad, 5000ms));
    EXPECT_NO_THROW(f.get());
    EXPECT_THROW(bad.get(), std::runtime_error);
    EXPECT_EQ((*engine)->restarts(), 0);
}

TEST(AsioStockfish, CancelPendingDropsQueuedSearches) {
    const auto exe = stockfish_path();
    if (!exe) GTEST_SKIP() << "set CHESSCPP_STOCKFISH to run this test";
    auto engine = AsioUciEngine::start({.exe = *exe});
    ASSERT_TRUE(engine.has_value()) << engine.error();
    std::vector<std::future<SearchResult>> futures;
    for (int i = 0; i < 5; ++i) futures.push_back((*engine)->search({.fen = std::string(StartFen), .movetime = 2000ms}));
    std::this_thread::sleep_for(100ms);
    const auto t0 = Clock::now();
    (*engine)->cancel_pending();
    int cancelled = 0;
    for (auto& f : futures) {
        ASSERT_TRUE(ready_within(f, 3000ms));
        try {
            f.get();
        } catch (const std::runtime_error&) {
            ++cancelled;
        }
    }
    EXPECT_EQ(cancelled, 4);  // the running one finishes early with a result
    EXPECT_LT(Clock::now() - t0, 1500ms);
}

TEST(AsioStockfish, DestructorWithWorkInFlightDoesNotHang) {
    const auto exe = stockfish_path();
    if (!exe) GTEST_SKIP() << "set CHESSCPP_STOCKFISH to run this test";
    auto engine = AsioUciEngine::start({.exe = *exe});
    ASSERT_TRUE(engine.has_value()) << engine.error();
    auto f = (*engine)->search({.fen = std::string(StartFen), .movetime = 10'000ms});
    std::this_thread::sleep_for(100ms);
    const auto t0 = Clock::now();
    engine->reset();
    EXPECT_LT(Clock::now() - t0, 3000ms);
    EXPECT_TRUE(ready_within(f, 100ms));
}

TEST(AsioStockfish, ManyCallersFromManyThreads) {
    const auto exe = stockfish_path();
    if (!exe) GTEST_SKIP() << "set CHESSCPP_STOCKFISH to run this test";
    auto engine = AsioUciEngine::start({.exe = *exe});
    ASSERT_TRUE(engine.has_value()) << engine.error();
    std::atomic<int> answered = 0;
    {
        std::vector<std::jthread> callers;
        for (int t = 0; t < 4; ++t)
            callers.emplace_back([&] {
                for (int i = 0; i < 3; ++i) {
                    auto f = (*engine)->search({.fen = std::string(StartFen), .movetime = 20ms});
                    if (ready_within(f, 5000ms) && !f.get().bestmove.empty()) ++answered;
                }
            });
    }
    EXPECT_EQ(answered.load(), 12);
}

// ---------------------------------------------------------------------------
// A hung engine (tests/hung_engine.cpp): timeouts, restart, cancellation.
// Runs everywhere: no Stockfish needed.

#ifdef CHESSCPP_HUNG_ENGINE
TEST(AsioEngine, AHungSearchTimesOutAndTheEngineIsRestarted) {
    auto engine = AsioUciEngine::start({.exe = CHESSCPP_HUNG_ENGINE, .search_margin = 200ms});
    ASSERT_TRUE(engine.has_value()) << engine.error();
    EXPECT_EQ((*engine)->name(), "HungEngine");
    auto f = (*engine)->search({.fen = std::string(StartFen), .movetime = 50ms});
    // movetime + margin, then "stop" and 2 s more, then give up and restart.
    ASSERT_TRUE(ready_within(f, 5000ms));
    EXPECT_THROW(f.get(), std::runtime_error);
    EXPECT_EQ((*engine)->restarts(), 1);
}

TEST(AsioEngine, DestructorCancelsAHungSearch) {
    auto engine = AsioUciEngine::start(
        {.exe = CHESSCPP_HUNG_ENGINE, .search_margin = 60'000ms, .shutdown_grace = 300ms});
    ASSERT_TRUE(engine.has_value()) << engine.error();
    auto f = (*engine)->search({.fen = std::string(StartFen), .movetime = 50ms});
    std::this_thread::sleep_for(100ms);
    const auto t0 = Clock::now();
    engine->reset();  // "stop" is ignored: the destructor must cancel the read
    EXPECT_LT(Clock::now() - t0, 2000ms);
    ASSERT_TRUE(ready_within(f, 100ms));
    EXPECT_THROW(f.get(), std::runtime_error);
}
#endif
