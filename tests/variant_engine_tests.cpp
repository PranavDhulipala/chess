// Track 13: engines and variants. Our own engine plays every variant (with
// PeSTO and with NNUE); Stockfish plays standard chess and Chess960 only;
// supports() says which. The Stockfish tests need CHESSCPP_STOCKFISH.

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#include "core/game.hpp"
#include "core/notation.hpp"
#include "core/position.hpp"
#include "engine/fake_engine.hpp"
#include "engine/uci_engine.hpp"
#include "search/nnue_evaluator.hpp"
#include "search/own_engine.hpp"
#include "search/uci_server.hpp"

using namespace chess;
using namespace std::chrono_literals;

namespace {

std::optional<std::filesystem::path> stockfish() {
    const char* p = std::getenv("CHESSCPP_STOCKFISH");
    if (!p || !*p || !std::filesystem::exists(p)) return std::nullopt;
    return std::filesystem::path(p);
}

SearchRequest request(std::string fen, Variant v, std::chrono::milliseconds t = 300ms) {
    SearchRequest r;
    r.fen = std::move(fen);
    r.variant = v;
    r.movetime = t;
    return r;
}

// The position after `uci` is played in `fen`, or a failed test.
Position after(const std::string& fen, Variant v, const std::string& uci) {
    auto pos = Position::from_fen(fen, v);
    EXPECT_TRUE(pos.has_value());
    const auto m = parse_uci(*pos, uci);
    EXPECT_TRUE(m.has_value()) << uci << " is not legal in " << fen;
    if (m) pos->make_move(*m);
    return *pos;
}

// Win-in-one positions, one per variant, and what winning looks like.
struct WinInOne {
    const char* name;
    Variant variant;
    const char* fen;
};
const WinInOne Wins[] = {
    {"koth", Variant::KingOfTheHill, "k7/8/8/8/8/4K3/8/8 w - - 0 1"},      // Kd4 / Ke4
    {"threecheck", Variant::ThreeCheck, "k7/8/8/8/8/8/8/K6R w - - 0 1 +2+0"},  // Rh8+ is the third check
    {"atomic", Variant::Atomic, "4k3/3n4/8/8/8/8/8/3RK3 w - - 0 1"},       // Rxd7 blows up e8
    {"crazyhouse", Variant::Crazyhouse, "k7/8/1K6/8/8/8/8/8[Q] w - - 0 1"},  // Q@b7# or Q@a7#
};

void expect_wins(IEngine& engine, const WinInOne& w) {
    ASSERT_TRUE(engine.supports(w.variant));
    const SearchResult r = engine.search(request(w.fen, w.variant)).get();
    ASSERT_FALSE(r.bestmove.empty());
    const Position p = after(w.fen, w.variant, r.bestmove);
    const GameResult g = game_result(p);
    EXPECT_EQ(g.outcome, Outcome::WhiteWins) << w.name << ": " << r.bestmove << " does not win";
}

}  // namespace

TEST(VariantEngine, SupportsDefaultsToStandardOnly) {
    struct Minimal final : IEngine {
        void search_async(SearchRequest, SearchCallback) override {}
        void stop() override {}
        void cancel_pending() override {}
    } minimal;
    EXPECT_TRUE(minimal.supports(Variant::Standard));
    EXPECT_FALSE(minimal.supports(Variant::Chess960));
    EXPECT_FALSE(minimal.supports(Variant::Crazyhouse));
}

TEST(VariantEngine, FakeEngineReadsTheVariantFen) {
    FakeEngine fake;
    const auto r = fake.search(request("k7/8/1K6/8/8/8/8/8[Q] w - - 0 1", Variant::Crazyhouse)).get();
    EXPECT_FALSE(r.bestmove.empty());
}

TEST(VariantEngine, OwnEngineSupportsEveryVariant) {
    OwnEngine engine;
    for (const Variant v : AllVariants) EXPECT_TRUE(engine.supports(v)) << variant_name(v);
}

TEST(VariantEngine, OwnEngineFindsEachVariantWinWithPesto) {
    OwnEngine engine;
    for (const WinInOne& w : Wins) {
        SCOPED_TRACE(w.name);
        expect_wins(engine, w);
    }
}

TEST(VariantEngine, OwnEngineFindsEachVariantWinWithNnue) {
    auto setup = search::make_evaluator({.use_nnue = true, .eval_file = {}});
    if (!setup.nnue) GTEST_SKIP() << setup.description;
    OwnEngine engine({}, std::move(setup.evaluator));
    for (const WinInOne& w : Wins) {
        SCOPED_TRACE(w.name);
        expect_wins(engine, w);
    }
}

TEST(VariantEngine, OwnEnginePlaysChess960CastlingAsKingTakesRook) {
    // 960 position with king b1, rook a1: the only castling move is O-O-O as "b1a1".
    const std::string fen = "1k6/8/8/8/8/8/8/RK6 w A - 0 1";
    OwnEngine engine;
    const auto r = engine.search(request(fen, Variant::Chess960, 100ms)).get();
    const auto pos = Position::from_fen(fen, Variant::Chess960);
    ASSERT_TRUE(pos);
    const auto moves = pos->legal_moves();
    EXPECT_TRUE(std::ranges::any_of(moves, [&](const Move& m) { return to_uci(*pos, m, true) == r.bestmove; }))
        << r.bestmove;
    EXPECT_TRUE(std::ranges::any_of(moves, [&](const Move& m) { return to_uci(*pos, m, true) == "b1a1"; }));
}

TEST(VariantEngine, UciServerTakesTheVariantOption) {
    std::mutex mutex;
    std::condition_variable cv;
    std::vector<std::string> lines;
    search::UciServer server([&](std::string_view line) {
        std::lock_guard lock(mutex);
        lines.emplace_back(line);
        cv.notify_all();
    });
    server.handle("uci");
    {
        std::lock_guard lock(mutex);
        EXPECT_TRUE(std::ranges::any_of(lines, [](const std::string& l) { return l.starts_with("option name UCI_Variant"); }));
        EXPECT_TRUE(std::ranges::any_of(lines, [](const std::string& l) { return l.starts_with("option name UCI_Chess960"); }));
    }
    server.handle("setoption name UCI_Variant value crazyhouse");
    server.handle("position fen k7/8/1K6/8/8/8/8/8[Q] w - - 0 1");
    EXPECT_EQ(server.position().variant(), Variant::Crazyhouse);
    EXPECT_EQ(server.position().pocket(Color::White, PieceType::Queen), 1);
    server.handle("go depth 3");
    server.wait();
    std::unique_lock lock(mutex);
    const bool done = cv.wait_for(lock, 10s, [&] {
        return std::ranges::any_of(lines, [](const std::string& l) { return l.starts_with("bestmove "); });
    });
    ASSERT_TRUE(done);
    const auto best = std::ranges::find_if(lines, [](const std::string& l) { return l.starts_with("bestmove "); });
    EXPECT_TRUE(best->starts_with("bestmove Q@")) << *best;
}

TEST(VariantEngine, StockfishPlaysChess960AndRefusesOtherVariants) {
    const auto exe = stockfish();
    if (!exe) GTEST_SKIP() << "set CHESSCPP_STOCKFISH to run";
    auto engine = UciEngine::start({.exe = *exe});
    ASSERT_TRUE(engine) << engine.error();
    UciEngine& sf = **engine;
    EXPECT_TRUE(sf.supports(Variant::Standard));
    EXPECT_TRUE(sf.supports(Variant::Chess960));
    EXPECT_FALSE(sf.supports(Variant::Atomic));

    // Chess960 position 0 (BBQNNRKR): the answer must be a legal move in
    // king-takes-rook notation.
    const std::string fen = Position::chess960_start(0).fen();
    const auto pos = Position::from_fen(fen, Variant::Chess960);
    ASSERT_TRUE(pos);
    const auto r = sf.search(request(fen, Variant::Chess960, 200ms)).get();
    const auto moves = pos->legal_moves();
    EXPECT_TRUE(std::ranges::any_of(moves, [&](const Move& m) { return to_uci(*pos, m, true) == r.bestmove; }))
        << r.bestmove;

    // A 960 position where castling is legal: whatever Stockfish plays must parse.
    const std::string castle = "1k6/8/8/8/8/8/PPP5/RK6 w A - 0 1";
    SearchRequest only_castle = request(castle, Variant::Chess960, 100ms);
    only_castle.multipv = 1;
    const auto c = sf.search(only_castle).get();
    EXPECT_TRUE(parse_uci(*Position::from_fen(castle, Variant::Chess960), c.bestmove).has_value()) << c.bestmove;

    // Standard chess again afterwards: UCI_Chess960 goes back off.
    const auto s = sf.search(request(std::string(Position::start().fen()), Variant::Standard, 100ms)).get();
    EXPECT_TRUE(parse_uci(Position::start(), s.bestmove).has_value()) << s.bestmove;

    // Atomic: refused with an error, not a wrong move.
    EXPECT_THROW((void)sf.search(request("4k3/3n4/8/8/8/8/8/3RK3 w - - 0 1", Variant::Atomic)).get(), std::runtime_error);
}
