// Integration of tracks 9 and 10: the NNUE network inside our search.
// The incremental accumulators must follow every make/unmake (including null
// moves) exactly, on every thread; the engine must find the bundled network
// from the build tree, fall back to PeSTO when it can't, and switch through
// the UCI options UseNNUE / EvalFile.

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <vector>

#include "core/notation.hpp"
#include "core/position.hpp"
#include "search/nnue_evaluator.hpp"
#include "search/own_engine.hpp"
#include "search/search.hpp"
#include "search/uci_server.hpp"

using namespace chess;
using namespace chess::search;
using namespace std::chrono_literals;

namespace {

Position fen(std::string_view f) {
    auto p = Position::from_fen(f);
    EXPECT_TRUE(p.has_value()) << f;
    return p ? *p : Position::start();
}

std::shared_ptr<const nnue::Network> bundled_network() {
    const auto path = find_network();
    if (!path) return nullptr;
    auto net = nnue::load_network(*path);
    return net ? *net : nullptr;
}

// Wraps the NNUE evaluator and checks, at every evaluation the search makes,
// that the incremental accumulators equal a refresh from scratch.
class CheckingEvaluator final : public Evaluator {
public:
    struct Counters {
        std::atomic<long> evaluations{0};
        std::atomic<long> mismatches{0};
    };
    CheckingEvaluator(std::shared_ptr<const nnue::Network> net, std::shared_ptr<Counters> counters)
        : inner_(std::move(net)), counters_(std::move(counters)) {}

    int evaluate(const Position& pos) const override {
        const int incremental = inner_.evaluate(pos);
        counters_->evaluations.fetch_add(1, std::memory_order_relaxed);
        if (incremental != inner_.evaluate_from_scratch(pos)) counters_->mismatches.fetch_add(1, std::memory_order_relaxed);
        return incremental;
    }
    std::string_view name() const override { return "checking NNUE"; }
    std::unique_ptr<Evaluator> clone() const override {
        return std::make_unique<CheckingEvaluator>(inner_.nnue().network_ptr(), counters_);
    }
    void reset(const Position& root) override { inner_.reset(root); }
    void push(const Position& before, const Move& m) override { inner_.push(before, m); }
    void push_null() override { inner_.push_null(); }
    void pop() override { inner_.pop(); }

private:
    NnueEvaluator inner_;
    std::shared_ptr<Counters> counters_;
};

// Castling, en passant, promotions (with capture) and null-move positions.
constexpr std::string_view Positions[] = {
    "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
    "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",  // "kiwipete"
    "rnbqkbnr/ppp1p1pp/8/3pPp2/8/8/PPPP1PPP/RNBQKBNR w KQkq f6 0 3",        // e5xf6 en passant
    "n1n5/PPPk4/8/8/8/8/4Kppp/5N1N b - - 0 1",                               // promotions everywhere
    "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10",
};

}  // namespace

TEST(NnueSearch, BundledNetworkIsFoundFromTheBuildTree) {
    const auto path = find_network();
    ASSERT_TRUE(path.has_value()) << "data/nnue/chesscpp-768.nnue not found";
    EXPECT_EQ(path->filename().string(), DefaultNetworkName);
    const EvalSetup setup = make_evaluator({.use_nnue = true, .eval_file = {}});
    EXPECT_TRUE(setup.nnue) << setup.description;
    EXPECT_EQ(setup.evaluator->name(), "NNUE");
}

TEST(NnueSearch, FallsBackToPestoWhenTheNetworkIsMissing) {
    const EvalSetup missing = make_evaluator({.use_nnue = true, .eval_file = "no-such-network.nnue"});
    EXPECT_FALSE(missing.nnue);
    EXPECT_EQ(missing.evaluator->name(), "PeSTO");
    EXPECT_NE(missing.description.find("not found"), std::string::npos) << missing.description;

    EXPECT_FALSE(make_evaluator({}).nnue) << "PeSTO is the default until a network beats it";

    const EvalSetup off = make_evaluator({.use_nnue = false, .eval_file = {}});
    EXPECT_FALSE(off.nnue);
    EXPECT_EQ(off.description, "PeSTO");
}

TEST(NnueSearch, IncrementalEvaluationMatchesFromScratchEverywhere) {
    auto net = bundled_network();
    ASSERT_TRUE(net);
    auto counters = std::make_shared<CheckingEvaluator::Counters>();
    for (const auto f : Positions) {
        Search search({}, std::make_unique<CheckingEvaluator>(net, counters));
        Limits limits;
        limits.depth = 5;  // deep enough for null moves, LMR re-searches and quiescence
        const Result r = search.go(fen(f), {}, limits);
        EXPECT_NE(r.best.from, NoSquare) << f;
    }
    EXPECT_GT(counters->evaluations.load(), 1000);
    EXPECT_EQ(counters->mismatches.load(), 0);
}

TEST(NnueSearch, LazySmpThreadsEachKeepTheirOwnAccumulators) {
    auto net = bundled_network();
    ASSERT_TRUE(net);
    auto counters = std::make_shared<CheckingEvaluator::Counters>();
    Options options;
    options.threads = 4;
    Search search(options, std::make_unique<CheckingEvaluator>(net, counters));
    Limits limits;
    limits.depth = 6;
    const Result r = search.go(fen(Positions[1]), {}, limits);
    EXPECT_NE(r.best.from, NoSquare);
    EXPECT_EQ(counters->mismatches.load(), 0);
}

TEST(NnueSearch, FindsMatesAndTactics) {
    Search search({}, make_evaluator({.use_nnue = true, .eval_file = {}}).evaluator);
    ASSERT_EQ(search.evaluator().name(), "NNUE");
    Limits limits;
    limits.depth = 6;
    const Result mate = search.go(fen("kbK5/pp6/1P6/8/8/8/8/R7 w - - 0 1"), {}, limits);
    EXPECT_EQ(to_uci(mate.best), "a1a6");
    EXPECT_EQ(mate.score, mate_in(3));
    search.new_game();
    // Nd6+ forks king and queen: the network must still see that a queen is worth more than a knight.
    const Result fork = search.go(fen("4k3/6pp/8/1q6/4N3/8/6PP/4K3 w - - 0 1"), {}, limits);
    EXPECT_EQ(to_uci(fork.best), "e4d6");
}

TEST(NnueSearch, EvaluationIsNeverAMateScore) {
    const EvalSetup setup = make_evaluator({.use_nnue = true, .eval_file = {}});
    for (const auto f : Positions) {
        const int cp = setup.evaluator->evaluate(fen(f));
        EXPECT_FALSE(is_mate(cp)) << f;
    }
}

TEST(NnueSearch, OwnEngineWithNnuePlaysThroughIEngine) {
    OwnEngine engine({}, make_evaluator({.use_nnue = true, .eval_file = {}}).evaluator);
    EXPECT_EQ(engine.evaluation(), "NNUE");
    const SearchResult r = engine.search({.fen = "kbK5/pp6/1P6/8/8/8/8/R7 w - - 0 1", .movetime = 300ms}).get();
    EXPECT_EQ(r.bestmove, "a1a6");
}

TEST(NnueSearch, UciOptionsSwitchTheEvaluation) {
    std::vector<std::string> lines;
    UciServer server([&](std::string_view line) { lines.emplace_back(line); });
    EXPECT_EQ(server.evaluation(), "PeSTO") << "PeSTO is the default until a network beats it";
    server.handle("uci");
    const auto has = [&](std::string_view text) {
        for (const auto& l : lines)
            if (l.find(text) != std::string::npos) return true;
        return false;
    };
    EXPECT_TRUE(has("option name UseNNUE type check default false"));
    EXPECT_TRUE(has("option name EvalFile type string default chesscpp-768.nnue"));
    EXPECT_TRUE(has("info string evaluation PeSTO"));

    server.handle("setoption name UseNNUE value true");
    EXPECT_EQ(server.evaluation().rfind("NNUE", 0), 0u) << server.evaluation();
    server.handle("setoption name UseNNUE value false");
    EXPECT_EQ(server.evaluation(), "PeSTO");
    server.handle("setoption name UseNNUE value true");
    server.handle("setoption name EvalFile value Missing-File.nnue");
    EXPECT_EQ(server.evaluation().rfind("PeSTO: ", 0), 0u);
    EXPECT_NE(server.evaluation().find("Missing-File.nnue"), std::string::npos) << "file names keep their case";
    server.handle("setoption name EvalFile value chesscpp-768.nnue");
    EXPECT_EQ(server.evaluation().rfind("NNUE", 0), 0u);

    // And it still plays.
    lines.clear();
    server.handle("position fen 6k1/5ppp/8/8/8/8/5PPP/3R2K1 w - - 0 1");
    server.handle("go depth 3");
    server.wait();
    EXPECT_TRUE(has("bestmove d1d8"));
}
