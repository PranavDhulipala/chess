// Tests for the app layer: the coach's grading rules.

#include "app/coach.hpp"
#include "app/levels.hpp"
#include <gtest/gtest.h>

using namespace chess;

TEST(Coach, CentipawnsAndWinChance) {
    EXPECT_EQ(to_centipawns(Score::cp(42)), 42);
    EXPECT_TRUE(to_centipawns(Score::mate(1)) > to_centipawns(Score::mate(5)));
    EXPECT_TRUE(to_centipawns(Score::mate(5)) > 5'000);
    EXPECT_TRUE(to_centipawns(Score::mate(-2)) < to_centipawns(Score::cp(-3000)));
    EXPECT_TRUE(win_chance(0) == 0.0);
    EXPECT_TRUE(win_chance(300) > 0.4 && win_chance(300) < 0.6);
    EXPECT_TRUE(win_chance(-300) == -win_chance(300));
}

TEST(Coach, Thresholds) {
    EXPECT_TRUE(classify(0.5, true) == Grade::Best);
    EXPECT_TRUE(classify(0.05, false) == Grade::Good);
    EXPECT_TRUE(classify(0.15, false) == Grade::Inaccuracy);
    EXPECT_TRUE(classify(0.25, false) == Grade::Mistake);
    EXPECT_TRUE(classify(0.35, false) == Grade::Blunder);
}

TEST(Coach, OrdinaryMoves) {
    // Equal before, equal after: fine.
    EXPECT_TRUE(assess_move(Score::cp(20), Score::cp(-15), false).grade == Grade::Good);
    // Equal before, opponent +3 after: we hung a piece.
    EXPECT_TRUE(assess_move(Score::cp(20), Score::cp(300), false).grade == Grade::Blunder);
    // Already +9: dropping to +7 is not a blunder.
    EXPECT_TRUE(assess_move(Score::cp(900), Score::cp(-700), false).grade == Grade::Good);
}

TEST(Coach, AllowingMateIsABlunderEvenWhenAlreadyLosing) {
    // The game this rule came from: down a lot, then a move that allows mate in 1.
    const auto fb = assess_move(Score::cp(-600), Score::mate(1), false);
    EXPECT_TRUE(fb.grade == Grade::Blunder);
    EXPECT_TRUE(fb.note.find("checkmate in 1") != std::string::npos);
}

TEST(Coach, MakingAMateFaster) {
    EXPECT_TRUE(assess_move(Score::mate(-5), Score::mate(1), false).grade == Grade::Blunder);
    EXPECT_TRUE(assess_move(Score::mate(-5), Score::mate(3), false).grade == Grade::Mistake);
    // Best defence: still mated in 5 (now counted from the opponent's side). Nothing worse.
    EXPECT_TRUE(assess_move(Score::mate(-5), Score::mate(5), false).grade == Grade::Good);
}

TEST(Coach, MissingAForcedMate) {
    const auto fb = assess_move(Score::mate(2), Score::cp(-800), false);
    EXPECT_TRUE(fb.grade == Grade::Mistake);
    // Still mating, just slower: no penalty from the mate rules.
    EXPECT_TRUE(assess_move(Score::mate(2), Score::mate(-3), false).grade == Grade::Good);
    // Delivering mate (opponent is mated): fine.
    EXPECT_TRUE(assess_move(Score::mate(1), Score::mate(0), false).grade == Grade::Good);
}

TEST(Coach, PositionDescription) {
    EXPECT_EQ(describe_position(Score::cp(-200)), std::string("you are clearly better"));
    EXPECT_EQ(describe_position(Score::cp(10)), std::string("roughly equal"));
    EXPECT_EQ(describe_position(Score::mate(0)), std::string("you are delivering mate"));
    EXPECT_EQ(describe_position(Score::mate(2)), std::string("you are getting mated"));
}

TEST(Levels, ElevenWeakestFirst) {
    EXPECT_EQ(levels().size(), std::size_t{11});
    EXPECT_TRUE(levels().front().strength.skill_level == 0);
    EXPECT_TRUE(!levels().back().strength.elo.has_value());
}
