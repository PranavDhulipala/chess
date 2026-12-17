/**
 * @file strategy_tests.cpp
 * @brief Strategies: plans made of building blocks (app/strategy.hpp), and how
 *        the GameController plays them, including a Fuzzy goal that waits
 *        for a judge.
 */
#include <gtest/gtest.h>

#include <algorithm>

#include "app/game_controller.hpp"
#include "app/strategy.hpp"
#include "app_test_support.hpp"
#include "core/game.hpp"
#include "core/notation.hpp"

using namespace chess;
using namespace chess::testing;

namespace {

Square sq(std::string_view name) { return *parse_square(name); }
Position fen(std::string_view f) { return *Position::from_fen(f); }

std::vector<std::string> uci_of(const std::vector<Move>& moves) {
    std::vector<std::string> out;
    for (const Move& m : moves) out.push_back(to_uci(m));
    std::ranges::sort(out);
    return out;
}

Strategy one_step(Color side, std::vector<Rule> rules, int moves = 0) {
    Strategy s;
    s.side = side;
    s.steps.push_back(Step{"", std::move(rules), moves});
    return s;
}

// What the strategy allows in the last position of `game`.
StrategyMoves allowed(const Strategy& s, const Game& game, const std::vector<Move>* judged = nullptr) {
    const auto state = track_strategy(s, game.positions(), game.moves());
    return strategy_moves(s, state, game.position(), judged);
}

Game play(Position start, std::initializer_list<std::string_view> moves) {
    Game g(start);
    for (auto u : moves) g.play(*parse_uci(g.position(), u));
    return g;
}

}  // namespace

TEST(Strategy, CaptureTakesTheTargetWhenItCan) {
    const auto s = one_step(Color::White, {Rule{.kind = RuleKind::Capture, .piece = sq("d5"), .types = type_bit(PieceType::Rook)}});
    EXPECT_EQ(uci_of(allowed(s, Game(fen("4k3/8/8/R2q4/8/8/8/4K3 w - - 0 1"))).moves), std::vector<std::string>{"a5d5"});
}

TEST(Strategy, CaptureOtherwiseBringsAHunterCloser) {
    const auto s = one_step(Color::White, {Rule{.kind = RuleKind::Capture, .piece = sq("d5"), .types = type_bit(PieceType::Rook)}});
    const auto moves = uci_of(allowed(s, Game(fen("4k3/8/8/3q4/8/8/8/R3K3 w - - 0 1"))).moves);
    EXPECT_TRUE(std::ranges::contains(moves, "a1a5"));
    EXPECT_TRUE(std::ranges::contains(moves, "a1d1"));
    EXPECT_FALSE(std::ranges::contains(moves, "a1b1"));  // still two moves away
    EXPECT_FALSE(std::ranges::contains(moves, "e1e2"));  // the king doesn't hunt here
}

// "Hunt the queen with knights": a bishop taking it isn't the plan.
TEST(Strategy, CaptureOnlyCountsTheHunters) {
    const auto s = one_step(Color::White, {Rule{.kind = RuleKind::Capture, .piece = sq("d5"), .types = type_bit(PieceType::Knight)}});
    const auto moves = uci_of(allowed(s, Game(fen("4k3/8/8/3q4/8/1B6/8/N3K3 w - - 0 1"))).moves);
    EXPECT_FALSE(std::ranges::contains(moves, "b3d5"));
    EXPECT_TRUE(std::ranges::contains(moves, "a1c2"));
}

TEST(Strategy, CaptureIsDoneWhenTheTargetIsGone) {
    const auto s = one_step(Color::White, {Rule{.kind = RuleKind::Capture, .piece = sq("d5"), .types = type_bit(PieceType::Rook)}});
    const Game g = play(fen("4k3/8/8/R2q4/8/8/8/4K3 w - - 0 1"), {"a5d5"});
    EXPECT_TRUE(track_strategy(s, g.positions(), g.moves()).finished(s));
}

// A Reach goal that got there stays done, whatever happens to the piece
// later; one whose piece is taken on the way ends its step too (failed).
TEST(Strategy, ReachStaysDoneAndEndsIfThePieceIsTaken) {
    const auto knight_to = [](std::string_view target) {
        return one_step(Color::White, {Rule{.kind = RuleKind::Reach, .piece = sq("g1"), .square = sq(target)}});
    };
    const Game reached = play(Position::start(), {"g1f3", "e7e5", "f3e5"});
    const Strategy e5 = knight_to("e5"), g5 = knight_to("g5");
    EXPECT_TRUE(track_strategy(e5, reached.positions(), reached.moves()).finished(e5));
    EXPECT_FALSE(track_strategy(g5, reached.positions(), reached.moves()).finished(g5));
    const Game taken = play(Position::start(), {"g1f3", "e7e5", "f3e5", "d8e7", "d2d3", "e7e5"});  // the queen takes the knight
    EXPECT_TRUE(track_strategy(e5, taken.positions(), taken.moves()).finished(e5));
    EXPECT_TRUE(track_strategy(g5, taken.positions(), taken.moves()).finished(g5));
}

TEST(Strategy, StepsFollowEachOtherAndMovesLimitAStep) {
    Strategy s;
    s.side = Color::White;
    s.steps.push_back(Step{"Pawns only", {Rule{.kind = RuleKind::Only, .types = type_bit(PieceType::Pawn)}}, 2});
    s.steps.push_back(Step{"Knight out", {Rule{.kind = RuleKind::Reach, .piece = sq("g1"), .square = sq("f3")}}, 0});
    const auto first = allowed(s, Game(Position::start()));
    EXPECT_EQ(first.mode, StrategyMode::Following);
    EXPECT_EQ(first.moves.size(), 16u);  // every pawn move, nothing else
    const Game g = play(Position::start(), {"e2e4", "e7e5", "d2d4", "d7d5"});
    EXPECT_EQ(track_strategy(s, g.positions(), g.moves()).step, 1u);
    EXPECT_EQ(uci_of(allowed(s, g).moves), std::vector<std::string>{"g1f3"});
}

TEST(Strategy, KeepForbidsAndStuckStillKeepsTheConstraints) {
    // The bishop on a1 is shut in by the b2 pawn, which must stay: nothing helps.
    Strategy s = one_step(Color::White, {Rule{.kind = RuleKind::Reach, .piece = sq("a1"), .square = sq("e5")}});
    s.always.push_back(Rule{.kind = RuleKind::Keep, .piece = sq("b2")});
    const auto a = allowed(s, Game(fen("4k3/8/8/8/8/8/1PP5/B3K3 w - - 0 1")));
    EXPECT_EQ(a.mode, StrategyMode::Stuck);
    EXPECT_EQ(uci_of(a.moves), (std::vector<std::string>{"c2c3", "c2c4", "e1d1", "e1d2", "e1e2", "e1f1", "e1f2"}));
    // Without the Keep, opening the diagonal is progress.
    s.always.clear();
    EXPECT_EQ(uci_of(allowed(s, Game(fen("4k3/8/8/8/8/8/1PP5/B3K3 w - - 0 1"))).moves), (std::vector<std::string>{"b2b3", "b2b4"}));
}

TEST(Strategy, CastleClearsTheWayThenCastles) {
    const auto s = one_step(Color::White, {Rule{.kind = RuleKind::Castle, .castle = 1}});
    EXPECT_EQ(uci_of(allowed(s, Game(Position::start())).moves), (std::vector<std::string>{"g1f3", "g1h3"}));
    const Game ready(fen("r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1"));
    EXPECT_EQ(uci_of(allowed(s, ready).moves), std::vector<std::string>{"e1g1"});
    const Game castled = play(ready.position(), {"e1g1"});
    EXPECT_TRUE(track_strategy(s, castled.positions(), castled.moves()).finished(s));
}

TEST(Strategy, ApproachBringsPiecesNearTheirKing) {
    const auto s = one_step(Color::White, {Rule{.kind = RuleKind::Approach, .piece = sq("g8"), .types = PiecesNotPawns, .radius = 1, .count = 1}});
    const Position start = fen("6k1/8/8/8/8/8/8/K6Q w - - 0 1");
    EXPECT_EQ(uci_of(allowed(s, Game(start)).moves), (std::vector<std::string>{"h1h7", "h1h8"}));  // straight into the area
    const Game g = play(start, {"h1h7"});
    EXPECT_TRUE(track_strategy(s, g.positions(), g.moves()).finished(s));
}

TEST(Strategy, FuzzyWaitsForTheJudgeThenPlaysItsChoice) {
    const auto s = one_step(Color::White, {Rule{.kind = RuleKind::Fuzzy, .idea = "caveman"}}, 3);
    const Game g(Position::start());
    EXPECT_EQ(allowed(s, g).mode, StrategyMode::Judging);
    const std::vector<Move> judged{*parse_uci(g.position(), "h2h4"), *parse_uci(g.position(), "a2a4")};
    const auto a = allowed(s, g, &judged);
    EXPECT_EQ(a.mode, StrategyMode::Following);
    EXPECT_EQ(uci_of(a.moves), (std::vector<std::string>{"a2a4", "h2h4"}));
}

TEST(Strategy, NotItsTurnOrFinishedIsFree) {
    const auto s = one_step(Color::Black, {Rule{.kind = RuleKind::Reach, .piece = sq("g8"), .square = sq("f6")}});
    EXPECT_EQ(allowed(s, Game(Position::start())).mode, StrategyMode::Free);
}

// "Always" means always: its constraints outlive the steps, until the plan is cleared.
TEST(Strategy, AlwaysStillHoldsAfterTheLastStep) {
    auto s = one_step(Color::White, {Rule{.kind = RuleKind::Reach, .piece = sq("g1"), .square = sq("f3")}});
    s.always.push_back(Rule{.kind = RuleKind::Only, .types = type_bit(PieceType::Knight) | type_bit(PieceType::Pawn)});
    Game game(Position::start());
    ASSERT_TRUE(game.play(*parse_uci(game.position(), "g1f3")));
    ASSERT_TRUE(game.play(*parse_uci(game.position(), "e7e5")));
    const auto state = track_strategy(s, game.positions(), game.moves());
    ASSERT_TRUE(state.finished(s));
    const auto now = strategy_moves(s, state, game.position());
    EXPECT_EQ(now.mode, StrategyMode::Following);
    ASSERT_FALSE(now.moves.empty());
    for (const Move& m : now.moves) {
        const PieceType t = game.position().at(m.from).type;
        EXPECT_TRUE(t == PieceType::Knight || t == PieceType::Pawn) << to_uci(m);
    }
}

TEST(Strategy, OnlyThatLeavesNoMoveIsBroken) {
    const auto s = one_step(Color::White, {Rule{.kind = RuleKind::Only, .types = type_bit(PieceType::Rook)}}, 5);
    EXPECT_EQ(allowed(s, Game(Position::start())).mode, StrategyMode::Broken);
}

TEST(Strategy, ValidateExplainsWhatDoesntFit) {
    const Position start = Position::start();
    EXPECT_TRUE(validate(one_step(Color::White, {Rule{.kind = RuleKind::Reach, .piece = sq("a1"), .square = sq("a3")}}), start).empty());
    const auto has = [](const std::vector<std::string>& errors, std::string_view text) {
        return std::ranges::any_of(errors, [&](const std::string& e) { return e.find(text) != std::string::npos; });
    };
    EXPECT_TRUE(has(validate(one_step(Color::White, {Rule{.kind = RuleKind::Reach, .piece = sq("c1"), .square = sq("c2")}}), start),
                    "square colour"));
    EXPECT_TRUE(has(validate(one_step(Color::White, {Rule{.kind = RuleKind::Reach, .piece = sq("e4"), .square = sq("e5")}}), start),
                    "no piece on e4"));
    EXPECT_TRUE(has(validate(one_step(Color::White, {Rule{.kind = RuleKind::Capture, .piece = sq("e8")}}), start), "king can't be captured"));
    EXPECT_TRUE(has(validate(one_step(Color::White, {Rule{.kind = RuleKind::Only, .types = type_bit(PieceType::Pawn)}}), start),
                    "needs a number of moves"));
    Strategy goal_always = one_step(Color::White, {Rule{.kind = RuleKind::Castle}});
    goal_always.always.push_back(Rule{.kind = RuleKind::Castle});
    EXPECT_TRUE(has(validate(goal_always, start), "only Keep and Only"));

    // Goals that need a piece an "only" rule forbids to move.
    const Rule pawns_and_rooks{.kind = RuleKind::Only, .types = type_bit(PieceType::Pawn) | type_bit(PieceType::Rook)};
    Strategy castle_rooks = one_step(Color::White, {Rule{.kind = RuleKind::Castle}});
    castle_rooks.always.push_back(pawns_and_rooks);
    EXPECT_TRUE(has(validate(castle_rooks, start), "castling moves the king and a rook, but only pawns and rooks may move"));
    EXPECT_TRUE(has(validate(one_step(Color::White, {pawns_and_rooks, Rule{.kind = RuleKind::Reach, .piece = sq("g1"), .square = sq("f3")}}), start),
                    "getting the knight on g1 to f3 moves it, but only pawns and rooks may move"));
    EXPECT_TRUE(validate(one_step(Color::White, {pawns_and_rooks, Rule{.kind = RuleKind::Reach, .piece = sq("a1"), .square = sq("a3")}}), start)
                    .empty());
}

TEST(Strategy, DescribeInPlainWords) {
    const Position start = Position::start();
    EXPECT_EQ(describe(Rule{.kind = RuleKind::Reach, .piece = sq("a1"), .square = sq("a3")}, start), "get the rook on a1 to a3");
    EXPECT_EQ(describe(Rule{.kind = RuleKind::Capture, .piece = sq("d8")}, start), "capture their queen on d8");
    EXPECT_EQ(describe(Rule{.kind = RuleKind::Only, .types = type_bit(PieceType::Pawn) | type_bit(PieceType::Rook)}, start),
              "move only pawns and rooks");
    EXPECT_EQ(describe(Rule{.kind = RuleKind::Approach, .piece = sq("e8"), .types = AllPieceTypes}, start),
              "bring 2 pieces within 1 square of their king on e8");
}

// --- the controller -----------------------------------------------------------

namespace {

struct FakeJudge : IMoveJudge {
    struct Ask {
        std::string idea;
        std::vector<Move> candidates;
        std::function<void(std::vector<Move>)> done;
    };
    std::vector<Ask> asks;
    void judge_async(const Position&, const std::string& idea, const std::vector<Move>& candidates,
                     std::function<void(std::vector<Move>)> done) override {
        asks.push_back({idea, candidates, std::move(done)});
    }
};

struct Strategies : ::testing::Test {
    ManualEngine player, coach;
    ManualExecutor executor;
    ManualClock time;
    GameController gc{player, coach, executor, time};
    FakeJudge judge;
};

}  // namespace

TEST_F(Strategies, SetStrategyChecksItFirst) {
    gc.new_game(Position::start(), Color::White);
    const auto errors = gc.set_strategy(one_step(Color::White, {Rule{.kind = RuleKind::Reach, .piece = sq("e4"), .square = sq("e5")}}));
    EXPECT_FALSE(errors.empty());
    EXPECT_FALSE(gc.strategy(Color::White));
    EXPECT_TRUE(gc.set_strategy(one_step(Color::White, {Rule{.kind = RuleKind::Castle}})).empty());
    EXPECT_TRUE(gc.strategy(Color::White));
}

// "Use it" first (the judge is asked at once), then "Engine plays White": the
// engine's turn restarts while the judge is still thinking. Its answer must
// still get the engine moving.
TEST_F(Strategies, TheJudgesAnswerStillCountsAfterTheEngineTakesOver) {
    gc.set_judge(&judge);
    gc.new_game(Position::start(), Color::White);
    ASSERT_TRUE(gc.set_strategy(one_step(Color::White, {Rule{.kind = RuleKind::Fuzzy, .idea = "caveman"}}, 2)).empty());
    ASSERT_EQ(judge.asks.size(), 1u);
    gc.set_engine_plays(Color::White, true);
    EXPECT_EQ(player.pending(), 0u);  // waiting for the judge's answer
    judge.asks.back().done({*parse_uci(gc.game().position(), "h2h4")});
    executor.drain();
    ASSERT_EQ(player.pending(), 1u);
    EXPECT_EQ(player.request().searchmoves, std::vector<std::string>{"h2h4"});
}

TEST_F(Strategies, TheEngineWaitsForTheJudgeAndPlaysOneOfItsMoves) {
    gc.set_judge(&judge);
    gc.new_game(Position::start(), Color::White);
    gc.set_engine_plays(Color::White, true);  // the engine plays my side: it's thinking
    ASSERT_TRUE(gc.set_strategy(one_step(Color::White, {Rule{.kind = RuleKind::Fuzzy, .idea = "caveman"}}, 2)).empty());
    EXPECT_EQ(player.pending(), 0u);  // waiting for the judge, not searching
    ASSERT_FALSE(judge.asks.empty());
    EXPECT_EQ(judge.asks.back().idea, "caveman");
    EXPECT_EQ(judge.asks.back().candidates.size(), 20u);
    const Position& pos = gc.game().position();
    judge.asks.back().done({*parse_uci(pos, "h2h4")});
    executor.drain();
    ASSERT_EQ(player.pending(), 1u);
    EXPECT_EQ(player.request().searchmoves, std::vector<std::string>{"h2h4"});
}

// A goal for White, then one for Black: each side keeps its own plan, through moves.
TEST_F(Strategies, EachSideKeepsItsOwnPlan) {
    gc.new_game(Position::start(), Color::White);
    ASSERT_TRUE(gc.set_goal(sq("g1"), sq("f3")));
    ASSERT_TRUE(gc.set_goal(sq("b8"), sq("c6")));
    EXPECT_TRUE(gc.strategy(Color::White));
    EXPECT_TRUE(gc.strategy(Color::Black));
    ASSERT_TRUE(gc.play(*parse_uci(gc.game().position(), "e2e4")));
    EXPECT_TRUE(gc.strategy(Color::White));
    EXPECT_TRUE(gc.strategy(Color::Black));
}
