// Track 8: the gRPC analysis service. Built where gRPC is installed (Linux).
// A slow fake engine makes deadlines and cancellation testable anywhere; the
// Stockfish tests run when CHESSCPP_STOCKFISH points at an engine.

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include <grpcpp/grpcpp.h>

#include "core/notation.hpp"
#include "core/position.hpp"
#include "engine/fake_engine.hpp"
#include "engine/uci_engine.hpp"
#include "net/grpc_analysis.hpp"

namespace chess::net {
namespace {

using namespace std::chrono_literals;
namespace v1 = chesscpp::analysis::v1;

constexpr const char* StartFen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

// Thinks for the whole movetime (or until stop()), then answers like
// FakeEngine. Each search runs on its own thread, as a real engine's would.
class SlowEngine final : public IEngine {
public:
    ~SlowEngine() override {
        stop();
        for (auto& t : threads_) t.join();
    }
    void search_async(SearchRequest request, SearchCallback done) override {
        std::lock_guard lock(mutex_);
        stop_requested_ = false;
        threads_.emplace_back([this, request = std::move(request), done = std::move(done)] {
            {
                std::unique_lock lock(mutex_);
                wake_.wait_for(lock, request.movetime, [this] { return stop_requested_; });
            }
            FakeEngine instant;
            instant.search_async(request, done);
        });
    }
    void stop() override {
        {
            std::lock_guard lock(mutex_);
            stop_requested_ = true;
            ++stops_;
        }
        wake_.notify_all();
    }
    void cancel_pending() override { stop(); }
    int stops() {
        std::lock_guard lock(mutex_);
        return stops_;
    }

private:
    std::mutex mutex_;
    std::condition_variable wake_;
    bool stop_requested_ = false;
    int stops_ = 0;
    std::vector<std::thread> threads_;
};

// An in-process gRPC server on a free loopback port.
struct GrpcFixture {
    explicit GrpcFixture(IEngine& engine) : service(engine) {
        grpc::ServerBuilder builder;
        builder.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &port);
        builder.RegisterService(&service);
        server = builder.BuildAndStart();
        channel = grpc::CreateChannel("127.0.0.1:" + std::to_string(port), grpc::InsecureChannelCredentials());
        stub = v1::Analysis::NewStub(channel);
    }
    ~GrpcFixture() { server->Shutdown(std::chrono::system_clock::now() + 1s); }

    AnalysisService service;
    int port = 0;
    std::unique_ptr<grpc::Server> server;
    std::shared_ptr<grpc::Channel> channel;
    std::unique_ptr<v1::Analysis::Stub> stub;
};

void set_deadline(grpc::ClientContext& ctx, std::chrono::milliseconds in) {
    ctx.set_deadline(std::chrono::system_clock::now() + in);
}

TEST(NetGrpc, BestMoveFromAFakeEngine) {
    FakeEngine engine(Score::cp(31));
    GrpcFixture f(engine);
    ASSERT_NE(f.port, 0);
    grpc::ClientContext ctx;
    set_deadline(ctx, 5s);
    v1::BestMoveRequest req;
    req.set_fen(StartFen);
    req.set_multipv(2);
    v1::BestMoveReply reply;
    const grpc::Status s = f.stub->BestMove(&ctx, req, &reply);
    ASSERT_TRUE(s.ok()) << s.error_message();
    EXPECT_FALSE(reply.bestmove().empty());
    ASSERT_EQ(reply.lines_size(), 2);
    EXPECT_EQ(reply.lines(0).score(), 31);
    EXPECT_FALSE(reply.lines(0).mate());
}

TEST(NetGrpc, InvalidFenIsInvalidArgument) {
    FakeEngine engine;
    GrpcFixture f(engine);
    grpc::ClientContext ctx;
    set_deadline(ctx, 5s);
    v1::BestMoveRequest req;
    req.set_fen("not a position");
    v1::BestMoveReply reply;
    EXPECT_EQ(f.stub->BestMove(&ctx, req, &reply).error_code(), grpc::StatusCode::INVALID_ARGUMENT);
    EXPECT_EQ(engine.searches(), 0);
}

TEST(NetGrpc, AnalyzeStreamsOneUpdatePerStepWithDoublingTime) {
    SlowEngine engine;
    GrpcFixture f(engine);
    grpc::ClientContext ctx;
    set_deadline(ctx, 10s);
    v1::AnalyzeRequest req;
    req.set_fen(StartFen);
    req.set_first_movetime_ms(10);
    req.set_max_steps(4);
    auto reader = f.stub->Analyze(&ctx, req);
    std::vector<std::uint32_t> times;
    v1::AnalysisUpdate update;
    while (reader->Read(&update)) {
        EXPECT_EQ(update.step(), times.size() + 1);
        EXPECT_FALSE(update.bestmove().empty());
        times.push_back(update.movetime_ms());
    }
    const grpc::Status s = reader->Finish();
    ASSERT_TRUE(s.ok()) << s.error_message();
    EXPECT_EQ(times, (std::vector<std::uint32_t>{10, 20, 40, 80}));
}

TEST(NetGrpc, BestMovePastItsDeadlineStopsTheEngine) {
    SlowEngine engine;
    GrpcFixture f(engine);
    grpc::ClientContext ctx;
    set_deadline(ctx, 150ms);
    v1::BestMoveRequest req;
    req.set_fen(StartFen);
    req.set_movetime_ms(5000);
    v1::BestMoveReply reply;
    const auto start = std::chrono::steady_clock::now();
    const grpc::Status s = f.stub->BestMove(&ctx, req, &reply);
    EXPECT_EQ(s.error_code(), grpc::StatusCode::DEADLINE_EXCEEDED) << s.error_message();
    EXPECT_LT(std::chrono::steady_clock::now() - start, 2s);
    // The server notices too, and stops the search rather than finishing it.
    const auto until = std::chrono::steady_clock::now() + 2s;
    while (engine.stops() == 0 && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(10ms);
    EXPECT_GE(engine.stops(), 1);
}

TEST(NetGrpc, CancellingAnAnalyzeStreamStopsIt) {
    SlowEngine engine;
    GrpcFixture f(engine);
    grpc::ClientContext ctx;
    set_deadline(ctx, 30s);
    v1::AnalyzeRequest req;
    req.set_fen(StartFen);
    req.set_first_movetime_ms(20);
    req.set_max_steps(8);  // 20 ms .. 2.5 s per step: far longer than we wait
    auto reader = f.stub->Analyze(&ctx, req);
    v1::AnalysisUpdate update;
    ASSERT_TRUE(reader->Read(&update));
    EXPECT_EQ(update.step(), 1u);
    ctx.TryCancel();
    while (reader->Read(&update)) {
    }
    EXPECT_EQ(reader->Finish().error_code(), grpc::StatusCode::CANCELLED);
    const auto until = std::chrono::steady_clock::now() + 2s;
    while (engine.stops() == 0 && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(10ms);
    EXPECT_GE(engine.stops(), 1);
}

// --- with Stockfish ------------------------------------------------------------

std::unique_ptr<UciEngine> stockfish() {
    const char* path = std::getenv("CHESSCPP_STOCKFISH");
    if (path == nullptr || *path == '\0') return nullptr;
    UciEngine::Options o;
    o.exe = path;
    auto e = UciEngine::start(o);
    return e ? std::move(*e) : nullptr;
}

TEST(NetGrpcStockfish, BestMoveIsLegal) {
    auto engine = stockfish();
    if (!engine) GTEST_SKIP() << "set CHESSCPP_STOCKFISH to run";
    GrpcFixture f(*engine);
    grpc::ClientContext ctx;
    set_deadline(ctx, 10s);
    v1::BestMoveRequest req;
    // White mates in one: Qh5xf7.
    req.set_fen("r1bqkbnr/pppp1ppp/2n5/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR w KQkq - 4 4");
    req.set_movetime_ms(200);
    v1::BestMoveReply reply;
    const grpc::Status s = f.stub->BestMove(&ctx, req, &reply);
    ASSERT_TRUE(s.ok()) << s.error_message();
    EXPECT_EQ(reply.bestmove(), "h5f7");
    ASSERT_GT(reply.lines_size(), 0);
    EXPECT_TRUE(reply.lines(0).mate());
    EXPECT_EQ(reply.lines(0).score(), 1);
}

TEST(NetGrpcStockfish, AnalyzeStreamsUntilTheDeadline) {
    auto engine = stockfish();
    if (!engine) GTEST_SKIP() << "set CHESSCPP_STOCKFISH to run";
    GrpcFixture f(*engine);
    grpc::ClientContext ctx;
    set_deadline(ctx, 700ms);
    v1::AnalyzeRequest req;
    req.set_fen(StartFen);
    req.set_first_movetime_ms(50);
    req.set_max_steps(8);  // 50+100+200+400+... ms: the deadline comes first
    auto reader = f.stub->Analyze(&ctx, req);
    int updates = 0;
    v1::AnalysisUpdate update;
    while (reader->Read(&update)) {
        ++updates;
        auto pos = Position::from_fen(StartFen);
        ASSERT_TRUE(pos);
        bool legal = false;
        for (const auto& m : pos->legal_moves()) legal |= to_uci(m) == update.bestmove();
        EXPECT_TRUE(legal) << update.bestmove();
    }
    EXPECT_EQ(reader->Finish().error_code(), grpc::StatusCode::DEADLINE_EXCEEDED);
    EXPECT_GE(updates, 2);
    EXPECT_LT(updates, 8);
}

}  // namespace
}  // namespace chess::net
