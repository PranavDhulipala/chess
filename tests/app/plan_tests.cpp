/**
 * @file plan_tests.cpp
 * @brief Plans: "get this piece to that square".
 *
 * The distances behind it (plan.hpp) and how the GameController uses a
 * one-goal strategy (set_goal): the engine plays the plan, the coach prices it.
 */
#include <gtest/gtest.h>

#include <algorithm>

#include "app/game_controller.hpp"
#include "app/plan.hpp"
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

}  // namespace

// --- the rules ----------------------------------------------------------------

TEST(GoalDistance, CountsMovesForThatPieceAlone) {
    const Position start = Position::start();
    EXPECT_EQ(goal_distance(start, sq("g1"), sq("g1")), 0);
    EXPECT_EQ(goal_distance(start, sq("g1"), sq("f3")), 1);
    EXPECT_EQ(goal_distance(start, sq("g1"), sq("e5")), 2);
    EXPECT_EQ(goal_distance(start, sq("a1"), sq("a4")), std::nullopt);  // its own pawn is in the way
    EXPECT_EQ(goal_distance(start, sq("e4"), sq("e5")), std::nullopt);  // no piece there
    // An open file: one move; an enemy piece on the way is taken first.
    EXPECT_EQ(goal_distance(fen("4k3/8/8/8/8/8/1PPPPPPP/R3K3 w Q - 0 1"), sq("a1"), sq("a5")), 1);
    EXPECT_EQ(goal_distance(fen("4k3/8/8/n7/8/8/1PPPPPPP/R3K3 w Q - 0 1"), sq("a1"), sq("a8")), 2);
}

TEST(GoalDistance, BishopsKeepTheirColour) {
    EXPECT_EQ(goal_distance(fen("4k3/8/8/8/8/8/8/2B1K3 w - - 0 1"), sq("c1"), sq("c2")), std::nullopt);
}

TEST(MovesToward, ThePieceItselfOrWhatBlocksIt) {
    const Position start = Position::start();
    EXPECT_EQ(uci_of(moves_toward(start, sq("g1"), sq("e5"))), std::vector<std::string>{"g1f3"});
    // The rook can't move at all: only the pawn step that opens its file
    // helps (a2-a3 would block the target square itself).
    EXPECT_EQ(uci_of(moves_toward(start, sq("a1"), sq("a3"))), std::vector<std::string>{"a2a4"});
    // Not the side to move's piece: no moves.
    EXPECT_TRUE(moves_toward(start, sq("g8"), sq("f6")).empty());
    // Moves even the engine would never play count, if they bring it closer.
    EXPECT_EQ(uci_of(moves_toward(start, sq("h2"), sq("h5"))), std::vector<std::string>{"h2h4"});
    // h2-h3 is no closer to h5 than h2 itself (h4 is one move from either).
    // Two ways round for a knight: both count.
    EXPECT_EQ(uci_of(moves_toward(fen("4k3/8/8/8/4N3/8/8/4K3 w - - 0 1"), sq("e4"), sq("e6"))),
              (std::vector<std::string>{"e4c5", "e4g5"}));
}

TEST(FollowPiece, CastlingMovesTheRookToo) {
    const Position pos = fen("r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1");
    const Move oo = *parse_uci(pos, "e1g1");
    EXPECT_EQ(follow_piece(pos, sq("h1"), oo), sq("f1"));
    EXPECT_EQ(follow_piece(pos, sq("e1"), oo), sq("g1"));
    EXPECT_EQ(follow_piece(pos, sq("a1"), oo), sq("a1"));
    const Move ooo = *parse_uci(pos, "e1c1");
    EXPECT_EQ(follow_piece(pos, sq("a1"), ooo), sq("d1"));
}

TEST(FollowPiece, CapturedIncludingEnPassant) {
    const Position pos = fen("4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 1");
    const Move ep = *parse_uci(pos, "e5d6");
    EXPECT_EQ(follow_piece(pos, sq("d5"), ep), NoSquare);
    EXPECT_EQ(follow_piece(pos, sq("e5"), ep), sq("d6"));
}

// --- the controller -----------------------------------------------------------

namespace {

struct Plans : ::testing::Test {
    ManualEngine player, coach;
    ManualExecutor executor;
    ManualClock time;
    GameController gc{player, coach, executor, time};
    Move m(std::string_view uci) const { return *parse_uci(gc.game().position(), uci); }
};

}  // namespace

TEST_F(Plans, TheEngineOnlyConsidersMovesThatFollowThePlan) {
    gc.new_game(Position::start(), Color::Black);  // the engine plays White
    ASSERT_EQ(player.pending(), 1u);
    EXPECT_TRUE(player.request().searchmoves.empty());
    ASSERT_TRUE(gc.set_goal(sq("a1"), sq("a3")));  // the engine is thinking: it thinks again, with the plan
    ASSERT_EQ(player.pending(), 1u);
    EXPECT_EQ(player.request().searchmoves, std::vector<std::string>{"a2a4"});
    player.reply("a2a4");
    executor.drain();
    EXPECT_EQ(gc.game().moves().size(), 1u);
}

TEST_F(Plans, TheEngineTakesOverMySideWithMyPlan) {
    gc.new_game(Position::start(), Color::White);
    ASSERT_TRUE(gc.set_goal(sq("g1"), sq("e5")));
    gc.set_engine_plays(Color::White, true);
    ASSERT_EQ(player.pending(), 1u);
    EXPECT_EQ(player.request().searchmoves, std::vector<std::string>{"g1f3"});
}

TEST_F(Plans, OnceReachedTheEnginePlaysFreely) {
    gc.new_game(Position::start(), Color::Black);
    gc.set_goal(sq("g1"), sq("f3"));
    player.reply("g1f3");
    executor.drain();
    EXPECT_TRUE(gc.strategy_state(Color::White)->finished(*gc.strategy(Color::White)));
    gc.play(m("e7e5"));
    ASSERT_EQ(player.pending(), 1u);
    EXPECT_TRUE(player.request().searchmoves.empty());
}

TEST_F(Plans, TheCoachSaysWhatThePlanCosts) {
    gc.new_game(Position::start(), Color::White);
    ASSERT_EQ(coach.pending(), 1u);  // the start position, every move considered
    gc.set_goal(sq("h2"), sq("h5"));
    ASSERT_EQ(coach.pending(), 2u);  // and again, only the plan's moves
    EXPECT_EQ(coach.request(1).searchmoves, std::vector<std::string>{"h2h4"});
    EXPECT_FALSE(gc.plan_advice());
    coach.reply("e2e4", Score::cp(40));
    coach.reply("h2h4", Score::cp(-60));
    executor.drain();
    const auto advice = gc.plan_advice();
    ASSERT_TRUE(advice);
    EXPECT_EQ(to_uci(advice->move), "h2h4");
    EXPECT_GT(advice->cost, 0.0);
    EXPECT_NE(advice->grade, Grade::Best);
}

TEST_F(Plans, TakingBackPastThePlanForgetsIt) {
    gc.new_game(Position::start(), Color::White);
    gc.play(m("e2e4"));
    player.reply("e7e5");
    executor.drain();
    gc.set_goal(sq("g1"), sq("e5"));
    ASSERT_TRUE(gc.strategy(Color::White));
    gc.undo();
    EXPECT_FALSE(gc.strategy(Color::White));
}

TEST_F(Plans, BothSidesCanHaveAPlan) {
    gc.new_game(Position::start(), Color::White);
    EXPECT_TRUE(gc.set_goal(sq("g1"), sq("f3")));
    EXPECT_TRUE(gc.set_goal(sq("b8"), sq("c6")));
    EXPECT_TRUE(gc.strategy(Color::White));
    EXPECT_TRUE(gc.strategy(Color::Black));
    EXPECT_FALSE(gc.set_goal(sq("e4"), sq("e5")));  // no piece
    gc.clear_strategy(Color::Black);
    EXPECT_FALSE(gc.strategy(Color::Black));
}
