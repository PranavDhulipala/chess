// Track 9: OwnEngine (our search behind IEngine), Elo/SPRT statistics and
// the match runner.

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <future>

#include "core/notation.hpp"
#include "engine/fake_engine.hpp"
#include "match/match.hpp"
#include "match/sprt.hpp"
#include "search/own_engine.hpp"

using namespace chess;
using namespace chess::match;
using namespace std::chrono_literals;

// ---------------------------------------------------------------------------
// Elo and SPRT
// ---------------------------------------------------------------------------

TEST(Sprt, EloAndScore) {
    EXPECT_DOUBLE_EQ(elo_to_score(0), 0.5);
    EXPECT_NEAR(elo_to_score(100), 0.6401, 1e-4);
    EXPECT_NEAR(elo_to_score(-100), 1 - 0.6401, 1e-4);
    EXPECT_NEAR(score_to_elo(0.6401), 100, 0.1);
    for (const double elo : {-400.0, -35.0, 0.0, 7.5, 250.0}) EXPECT_NEAR(score_to_elo(elo_to_score(elo)), elo, 1e-9);
}

TEST(Sprt, EloEstimate) {
    const EloEstimate even = estimate_elo({.wins = 100, .draws = 100, .losses = 100});
    EXPECT_NEAR(even.elo, 0, 1e-9);
    EXPECT_GT(even.error95, 20);  // 300 games: about ±32 Elo
    EXPECT_LT(even.error95, 45);
    const EloEstimate ahead = estimate_elo({.wins = 100, .draws = 100, .losses = 50});
    EXPECT_NEAR(ahead.elo, 70.4, 0.1);  // 60% score
    // Four times the games: half the error bar.
    const EloEstimate more = estimate_elo({.wins = 400, .draws = 400, .losses = 200});
    EXPECT_NEAR(more.error95 * 2, ahead.error95, 1.0);
}

TEST(Sprt, Bounds) {
    const SprtBounds b = sprt_bounds(0.05, 0.05);
    EXPECT_NEAR(b.lower, -2.944, 1e-3);
    EXPECT_NEAR(b.upper, 2.944, 1e-3);
    const SprtBounds strict = sprt_bounds(0.01, 0.10);
    EXPECT_NEAR(strict.lower, std::log(0.10 / 0.99), 1e-12);
    EXPECT_NEAR(strict.upper, std::log(0.90 / 0.01), 1e-12);
}

TEST(Sprt, LogLikelihoodRatio) {
    // Worked example (see sprt.hpp): N = 250, x = 0.6, v = 0.14,
    // s0 = 0.5, s1 = E(10) = 0.514387:  LLR = 250 · 0.014387 · 0.185613 / 0.28 = 2.384
    EXPECT_NEAR(sprt_llr({.wins = 100, .draws = 100, .losses = 50}, 0, 10), 2.384, 0.01);
    // Scoring exactly between H0 and H1 gives no evidence either way.
    EXPECT_NEAR(sprt_llr({.wins = 0, .draws = 0, .losses = 0}, 0, 10), 0, 1e-12);
    // Losing more than winning is evidence for H0.
    EXPECT_LT(sprt_llr({.wins = 40, .draws = 100, .losses = 60}, 0, 10), 0);
    // The LLR grows with the number of games at the same score.
    const double small = sprt_llr({.wins = 30, .draws = 30, .losses = 15}, 0, 10);
    const double big = sprt_llr({.wins = 300, .draws = 300, .losses = 150}, 0, 10);
    EXPECT_NEAR(big, 10 * small, 1e-9);
    // No spread yet (all wins) is still finite and points to H1.
    const double all_wins = sprt_llr({.wins = 10, .draws = 0, .losses = 0}, 0, 10);
    EXPECT_TRUE(std::isfinite(all_wins));
    EXPECT_GT(all_wins, 0);
    EXPECT_TRUE(std::isfinite(sprt_llr({.wins = 0, .draws = 10, .losses = 0}, 0, 10)));
}

TEST(Sprt, Decision) {
    const SprtBounds b = sprt_bounds(0.05, 0.05);
    EXPECT_EQ(sprt_decide(0.0, b), SprtDecision::Continue);
    EXPECT_EQ(sprt_decide(3.0, b), SprtDecision::AcceptH1);
    EXPECT_EQ(sprt_decide(-3.0, b), SprtDecision::AcceptH0);
}

// ---------------------------------------------------------------------------
// OwnEngine: the search behind IEngine
// ---------------------------------------------------------------------------

TEST(OwnEngine, FindsMateThroughIEngine) {
    OwnEngine engine;
    const SearchResult r =
        engine.search({.fen = "kbK5/pp6/1P6/8/8/8/8/R7 w - - 0 1", .movetime = 300ms}).get();
    EXPECT_EQ(r.bestmove, "a1a6");
    ASSERT_TRUE(r.score().has_value());
    EXPECT_EQ(*r.score(), Score::mate(2));
    ASSERT_FALSE(r.lines.empty());
    EXPECT_EQ(r.lines[0].pv.front(), "a1a6");
}

TEST(OwnEngine, MatedAndInvalid) {
    OwnEngine engine;
    const SearchResult mated = engine.search({.fen = "R5k1/5ppp/8/8/8/8/5PPP/6K1 b - - 0 1", .movetime = 100ms}).get();
    EXPECT_TRUE(mated.bestmove.empty());
    EXPECT_EQ(*mated.score(), Score::mate(0));
    EXPECT_THROW(engine.search({.fen = "nonsense"}).get(), std::runtime_error);
}

TEST(OwnEngine, StrengthCapsTheDepth) {
    OwnEngine engine;
    const SearchResult weak = engine.search({.fen = std::string(StartFen), .movetime = 2000ms, .strength = Strength::skill(0)}).get();
    ASSERT_FALSE(weak.lines.empty());
    EXPECT_EQ(weak.lines[0].depth, 1);
}

TEST(OwnEngine, StopAndCancel) {
    OwnEngine engine;
    std::promise<SearchOutcome> first, second;
    engine.search_async({.fen = std::string(StartFen), .movetime = 10'000ms},
                        [&](SearchOutcome o) { first.set_value(std::move(o)); });
    engine.search_async({.fen = std::string(StartFen), .movetime = 10'000ms},
                        [&](SearchOutcome o) { second.set_value(std::move(o)); });
    std::this_thread::sleep_for(100ms);
    const auto start = std::chrono::steady_clock::now();
    engine.cancel_pending();  // drops the queued one, stops the running one
    const SearchOutcome a = first.get_future().get();
    const SearchOutcome b = second.get_future().get();
    EXPECT_LT(std::chrono::steady_clock::now() - start, 1s);
    ASSERT_TRUE(a.has_value()) << "the running search still reports its best move";
    EXPECT_FALSE(a->bestmove.empty());
    ASSERT_FALSE(b.has_value());
    EXPECT_EQ(b.error(), "cancelled");
}

// ---------------------------------------------------------------------------
// Matches
// ---------------------------------------------------------------------------

TEST(Match, ParseOpenings) {
    const auto fens = parse_openings("# comment\n\ne2e4 e7e5\n8/8/8/8/8/8/8/K6k w - - 0 1\r\n");
    ASSERT_TRUE(fens.has_value()) << fens.error();
    ASSERT_EQ(fens->size(), 2u);
    EXPECT_EQ((*fens)[0], "rnbqkbnr/pppp1ppp/8/4p3/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 2");
    EXPECT_FALSE(parse_openings("e2e5").has_value());
    EXPECT_FALSE(parse_openings("# nothing\n").has_value());
}

TEST(Match, PlayGameEndsWithAResult) {
    FakeEngine white, black;  // both play their first legal move
    Settings s;
    s.max_plies = 40;
    const GameRecord g = play_game(white, black, std::string(StartFen), s, Strength::full(), Strength::full());
    EXPECT_FALSE(g.reason.empty());
    EXPECT_LE(g.moves.size(), 40u);
}

TEST(Match, OwnEngineBeatsARandomMover) {
    // A sanity check of the whole pipeline: our engine against "first legal move".
    Player own{"own", [] { return std::make_unique<OwnEngine>(); }};
    Player fake{"first-move", [] { return std::make_unique<FakeEngine>(); }};
    Settings s;
    s.games = 2;
    s.concurrency = 2;
    s.movetime = 20ms;
    s.max_plies = 200;
    const std::vector<std::string> openings{std::string(StartFen)};
    int reported = 0;
    const MatchResult r = run_match(own, fake, openings, s, [&](const Progress&) { ++reported; });
    EXPECT_EQ(r.wdl.games(), 2);
    EXPECT_EQ(reported, 2);
    EXPECT_EQ(r.wdl.wins, 2);
    EXPECT_NE(r.games[0].a_white, r.games[1].a_white);
}
