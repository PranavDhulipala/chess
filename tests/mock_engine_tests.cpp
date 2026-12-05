// Track 3: gMock. A mock engine records how it is called and answers as the
// test scripts it, so we can test code that *uses* an IEngine: here the
// IEngine::search() future wrapper.
//
// FakeEngine (src/engine/fake_engine.hpp) vs a mock:
//   a fake is a small working implementation: good for "does the app work
//     with an engine at all";
//   a mock checks the *interaction*: was search_async called once, with
//     which request, was stop() never called; and lets a test answer late,
//     from another thread, or with an error.

#include <chrono>
#include <future>
#include <stdexcept>
#include <thread>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include "core/position.hpp"
#include "engine/engine.hpp"

namespace {

using namespace chess;
using ::testing::_;
using ::testing::Field;
using ::testing::StrictMock;

class MockEngine : public IEngine {
public:
    MOCK_METHOD(void, search_async, (SearchRequest request, SearchCallback done), (override));
    MOCK_METHOD(void, stop, (), (override));
    MOCK_METHOD(void, cancel_pending, (), (override));
};

// Fixture: every test gets a StrictMock (any call the test did not expect
// fails the test) and a standard request.
class EngineFuture : public ::testing::Test {
protected:
    StrictMock<MockEngine> engine_;
    SearchRequest request_{.fen = std::string(StartFen), .movetime = std::chrono::milliseconds(100)};
};

TEST_F(EngineFuture, ForwardsTheRequestAndDeliversTheResult) {
    EXPECT_CALL(engine_, search_async(Field(&SearchRequest::fen, std::string(StartFen)), _))
        .WillOnce([](SearchRequest, SearchCallback done) { done(SearchResult{.bestmove = "e2e4", .lines = {}}); });
    auto future = engine_.search(request_);
    ASSERT_EQ(future.wait_for(std::chrono::seconds(0)), std::future_status::ready);
    EXPECT_EQ(future.get().bestmove, "e2e4");
}

TEST_F(EngineFuture, ErrorsBecomeExceptions) {
    EXPECT_CALL(engine_, search_async(_, _)).WillOnce([](SearchRequest, SearchCallback done) {
        done(std::unexpected(std::string("engine: crashed")));
    });
    auto future = engine_.search(request_);
    try {
        future.get();
        FAIL() << "expected an exception";
    } catch (const std::runtime_error& e) {
        EXPECT_STREQ(e.what(), "engine: crashed");
    }
}

TEST_F(EngineFuture, ResultMayArriveLaterFromAnotherThread) {
    // Real engines call back on their own thread. Keep the callback, answer
    // from a thread we start, and check the future wakes up.
    SearchCallback saved;
    EXPECT_CALL(engine_, search_async(_, _)).WillOnce([&](SearchRequest, SearchCallback done) {
        saved = std::move(done);
    });
    auto future = engine_.search(request_);
    EXPECT_EQ(future.wait_for(std::chrono::milliseconds(0)), std::future_status::timeout);
    std::thread engine_thread([&] { saved(SearchResult{.bestmove = "g1f3", .lines = {}}); });
    EXPECT_EQ(future.get().bestmove, "g1f3");
    engine_thread.join();
}

TEST_F(EngineFuture, OneSearchMeansOneCallAndNoStop) {
    // StrictMock already fails on an unexpected stop() / cancel_pending();
    // Times(1) makes the count explicit.
    EXPECT_CALL(engine_, search_async(_, _)).Times(1).WillOnce([](SearchRequest r, SearchCallback done) {
        done(SearchResult{.bestmove = r.multipv == 3 ? "d2d4" : "", .lines = {}});
    });
    request_.multipv = 3;
    EXPECT_EQ(engine_.search(request_).get().bestmove, "d2d4");
}

}  // namespace
