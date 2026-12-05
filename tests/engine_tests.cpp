// Track 4 tests: the blocking queue, the UCI parser, the process wrapper and
// the engine client. The Stockfish tests run only when the environment
// variable CHESSCPP_STOCKFISH points to a Stockfish executable.

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <thread>

#include "engine/fake_engine.hpp"
#include "engine/uci.hpp"
#include "engine/uci_engine.hpp"
#include <gtest/gtest.h>
#include "util/blocking_queue.hpp"

using namespace chess;
using namespace std::chrono_literals;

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
// BlockingQueue

TEST(Queue, FIFOOrder) {
    BlockingQueue<int> q(10);
    for (int i = 0; i < 5; ++i) EXPECT_TRUE(q.push(i));
    for (int i = 0; i < 5; ++i) EXPECT_EQ(q.pop().value_or(-1), i);
}

TEST(Queue, TryPushFailsWhenFullAndKeepsTheValue) {
    BlockingQueue<std::string> q(1);
    std::string a = "a", b = "b";
    EXPECT_TRUE(q.try_push(std::move(a)));
    EXPECT_TRUE(!q.try_push(std::move(b)));
    EXPECT_EQ(b, std::string("b"));  // not moved from
}

TEST(Queue, PopForTimesOutOnAnEmptyQueue) {
    BlockingQueue<int> q(1);
    const auto t0 = std::chrono::steady_clock::now();
    EXPECT_TRUE(!q.pop_for(30ms).has_value());
    EXPECT_TRUE(std::chrono::steady_clock::now() - t0 >= 25ms);
    EXPECT_TRUE(!q.closed());
}

TEST(Queue, CloseWakesABlockedConsumerAndDrainsTheRest) {
    BlockingQueue<int> q(4);
    q.push(1);
    q.close();
    EXPECT_TRUE(!q.push(2));
    EXPECT_EQ(q.pop().value_or(-1), 1);  // still drains
    EXPECT_TRUE(!q.pop().has_value());        // then reports closed

    BlockingQueue<int> empty(1);
    auto consumer = std::async(std::launch::async, [&] { return empty.pop(); });
    std::this_thread::sleep_for(20ms);
    empty.close();
    EXPECT_TRUE(ready_within(consumer, 1000ms));
}

TEST(Queue, AFullQueueBlocksTheProducerBackpressure) {
    BlockingQueue<int> q(1);
    q.push(1);
    std::atomic<bool> pushed = false;
    std::jthread producer([&] {
        q.push(2);
        pushed = true;
    });
    std::this_thread::sleep_for(30ms);
    EXPECT_TRUE(!pushed);  // still waiting for room
    EXPECT_EQ(q.pop().value_or(-1), 1);
    producer.join();
    EXPECT_TRUE(pushed);
}

TEST(Queue, ManyProducersAndConsumersLoseNothing) {
    BlockingQueue<int> q(8);
    constexpr int producers = 4, per_producer = 2000;
    std::atomic<long long> sum = 0;
    std::atomic<int> count = 0;
    {
        std::vector<std::jthread> consumers;
        for (int c = 0; c < 3; ++c)
            consumers.emplace_back([&] {
                while (auto v = q.pop()) {
                    sum += *v;
                    ++count;
                }
            });
        {
            std::vector<std::jthread> prods;
            for (int p = 0; p < producers; ++p)
                prods.emplace_back([&] {
                    for (int i = 1; i <= per_producer; ++i) q.push(i);
                });
        }  // all producers joined
        q.close();
    }  // consumers joined
    EXPECT_EQ(count.load(), producers * per_producer);
    EXPECT_EQ(sum.load(), 1LL * producers * per_producer * (per_producer + 1) / 2);
}

// ---------------------------------------------------------------------------
// UCI parsing

TEST(Uci, InfoLineWithCpScoreAndPv) {
    const auto info = parse_info("info depth 18 seldepth 25 multipv 2 score cp -34 nodes 99 nps 5 pv e2e4 e7e5 g1f3");
    EXPECT_TRUE(info.has_value());
    if (!info) return;
    EXPECT_EQ(info->depth, 18);
    EXPECT_EQ(info->multipv, 2);
    EXPECT_TRUE(info->score == Score::cp(-34));
    EXPECT_EQ(info->pv.size(), std::size_t{3});
    EXPECT_EQ(info->pv.front(), std::string("e2e4"));
}

TEST(Uci, InfoLineWithMateScoreBoundsAndNoMultipv) {
    const auto info = parse_info("info depth 30 score mate -3 upperbound pv h7h6 d8h4");
    EXPECT_TRUE(info.has_value());
    if (!info) return;
    EXPECT_EQ(info->multipv, 1);
    EXPECT_TRUE(info->score == Score::mate(-3));
    EXPECT_EQ(info->pv.size(), std::size_t{2});
}

TEST(Uci, LinesThatAreNotScoredInfos) {
    EXPECT_TRUE(!parse_info("info currmove e2e4 currmovenumber 1").has_value());
    EXPECT_TRUE(!parse_info("info string NNUE evaluation using nn.nnue").has_value());
    EXPECT_TRUE(!parse_info("bestmove e2e4").has_value());
    EXPECT_TRUE(!parse_info("info depth 5 score cp abc pv e2e4").has_value());
}

TEST(Uci, Bestmove) {
    // Keep the result in a variable: `parse_bestmove(...)->move` would be a
    // reference into a temporary that dies at the end of the statement, and
    // CHECK_EQ binds it to a reference (a real dangling-reference bug we hit).
    const auto b = parse_bestmove("bestmove e2e4 ponder e7e5");
    EXPECT_EQ(b->move, std::string("e2e4"));
    EXPECT_EQ(b->ponder, std::string("e7e5"));
    EXPECT_TRUE(parse_bestmove("bestmove (none)")->move.empty());
    EXPECT_TRUE(!parse_bestmove("info depth 1").has_value());
}

TEST(Uci, ScoreText) {
    EXPECT_EQ(to_string(Score::cp(34)), std::string("+0.34"));
    EXPECT_EQ(to_string(Score::cp(-120)), std::string("-1.20"));
    EXPECT_EQ(to_string(Score::mate(3)), std::string("#3"));
}

// ---------------------------------------------------------------------------
// FakeEngine and the IEngine::search() future wrapper

TEST(FakeEngine, AnswersThroughAFuture) {
    FakeEngine engine(Score::cp(25));
    auto f = engine.search({.fen = std::string(StartFen)});
    EXPECT_TRUE(ready_within(f, 100ms));
    const auto r = f.get();
    EXPECT_TRUE(!r.bestmove.empty());
    EXPECT_TRUE(r.score() == Score::cp(25));
}

TEST(FakeEngine, ErrorsBecomeExceptionsInTheFuture) {
    FakeEngine engine;
    auto f = engine.search({.fen = "not a fen"});
    bool threw = false;
    try {
        f.get();
    } catch (const std::runtime_error&) {
        threw = true;
    }
    EXPECT_TRUE(threw);
}

// ---------------------------------------------------------------------------
// Real Stockfish (skipped without CHESSCPP_STOCKFISH)

TEST(Process, SpawningAMissingProgramFailsCleanly) {
    auto p = ChildProcess::spawn("this-program-does-not-exist-12345");
    EXPECT_TRUE(!p.has_value());
}

TEST(Stockfish, HandshakeSearchMultipvMate) {
    const auto exe = stockfish_path();
    if (!exe) {
        GTEST_SKIP() << "set CHESSCPP_STOCKFISH to run this test";
    }
    auto engine = UciEngine::start({.exe = *exe});
    EXPECT_TRUE(engine.has_value());
    if (!engine) return;
    EXPECT_TRUE((*engine)->name().starts_with("Stockfish"));

    auto best = (*engine)->search({.fen = std::string(StartFen), .movetime = 100ms});
    EXPECT_TRUE(ready_within(best, 5000ms));
    EXPECT_TRUE(!best.get().bestmove.empty());

    auto multi = (*engine)->search({.fen = std::string(StartFen), .movetime = 200ms, .multipv = 5});
    EXPECT_TRUE(ready_within(multi, 5000ms));
    EXPECT_EQ(multi.get().lines.size(), std::size_t{5});

    // White mates in one with Qb8#.
    auto mate = (*engine)->search({.fen = "7k/8/6K1/8/8/8/8/1Q6 w - - 0 1", .movetime = 100ms});
    EXPECT_TRUE(ready_within(mate, 5000ms));
    const auto m = mate.get();
    EXPECT_EQ(m.bestmove, std::string("b1b8"));
    EXPECT_TRUE(m.score() == Score::mate(1));
}

TEST(Stockfish, InvalidPositionsAreRefusedNotSent) {
    const auto exe = stockfish_path();
    if (!exe) GTEST_SKIP() << "set CHESSCPP_STOCKFISH to run this test";
    auto engine = UciEngine::start({.exe = *exe});
    if (!engine) return;
    // Black is in check but it is White's move: impossible, and it crashes Stockfish.
    auto f = (*engine)->search({.fen = "4k3/8/8/8/8/8/8/4KR2 w - - 0 1"});  // legal, control
    auto bad = (*engine)->search({.fen = "4k3/4R3/8/8/8/8/8/4K3 w - - 0 1"});
    EXPECT_TRUE(ready_within(f, 5000ms));
    EXPECT_TRUE(ready_within(bad, 5000ms));
    bool threw = false;
    try {
        bad.get();
    } catch (const std::runtime_error&) {
        threw = true;
    }
    EXPECT_TRUE(threw);
    EXPECT_EQ((*engine)->restarts(), 0);
}

TEST(Stockfish, CancelPendingDropsQueuedSearches) {
    const auto exe = stockfish_path();
    if (!exe) GTEST_SKIP() << "set CHESSCPP_STOCKFISH to run this test";
    auto engine = UciEngine::start({.exe = *exe});
    if (!engine) return;
    std::vector<std::future<SearchResult>> futures;
    for (int i = 0; i < 5; ++i) futures.push_back((*engine)->search({.fen = std::string(StartFen), .movetime = 2000ms}));
    std::this_thread::sleep_for(100ms);
    const auto t0 = std::chrono::steady_clock::now();
    (*engine)->cancel_pending();
    int cancelled = 0;
    for (auto& f : futures) {
        EXPECT_TRUE(ready_within(f, 3000ms));
        try {
            f.get();
        } catch (const std::runtime_error&) {
            ++cancelled;
        }
    }
    EXPECT_EQ(cancelled, 4);  // the running one finishes early with a result
    EXPECT_TRUE(std::chrono::steady_clock::now() - t0 < 1500ms);
}

TEST(Stockfish, DestructorWithWorkInFlightDoesNotHang) {
    const auto exe = stockfish_path();
    if (!exe) GTEST_SKIP() << "set CHESSCPP_STOCKFISH to run this test";
    auto engine = UciEngine::start({.exe = *exe});
    if (!engine) return;
    auto f = (*engine)->search({.fen = std::string(StartFen), .movetime = 10'000ms});
    std::this_thread::sleep_for(100ms);
    const auto t0 = std::chrono::steady_clock::now();
    engine->reset();
    EXPECT_TRUE(std::chrono::steady_clock::now() - t0 < 3000ms);
    EXPECT_TRUE(ready_within(f, 100ms));
}
