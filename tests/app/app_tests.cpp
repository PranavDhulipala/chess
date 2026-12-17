/**
 * @file app_tests.cpp
 * @brief The coach's grading rules, the move ranking and the strength levels.
 */

#include "app/coach.hpp"
#include "app/ranking.hpp"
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
    EXPECT_TRUE(classify(0.01, false) == Grade::Excellent);
    EXPECT_TRUE(classify(0.05, false) == Grade::Good);
    EXPECT_TRUE(classify(0.15, false) == Grade::Inaccuracy);
    EXPECT_TRUE(classify(0.25, false) == Grade::Mistake);
    EXPECT_TRUE(classify(0.35, false) == Grade::Blunder);
}

TEST(Coach, OrdinaryMoves) {
    // Equal before, equal after: fine.
    EXPECT_TRUE(assess_move(Score::cp(20), Score::cp(-15), false).grade == Grade::Excellent);
    EXPECT_TRUE(assess_move(Score::cp(20), Score::cp(10), false).grade == Grade::Good);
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
    EXPECT_TRUE(assess_move(Score::mate(-5), Score::mate(5), false).grade == Grade::Excellent);
}

TEST(Coach, MissingAForcedMate) {
    const auto fb = assess_move(Score::mate(2), Score::cp(-800), false);
    EXPECT_TRUE(fb.grade == Grade::Mistake);
    // Still mating, just slower: no penalty from the mate rules.
    EXPECT_TRUE(assess_move(Score::mate(2), Score::mate(-3), false).grade == Grade::Excellent);
    // Delivering mate (opponent is mated): fine.
    EXPECT_TRUE(assess_move(Score::mate(1), Score::mate(0), false).grade == Grade::Excellent);
}

TEST(Coach, GradesAreOrderedBestToWorst) {
    EXPECT_TRUE(is_good(Grade::Brilliant) && is_good(Grade::Great) && is_good(Grade::Excellent) && is_good(Grade::Good));
    EXPECT_FALSE(is_good(Grade::Inaccuracy));
    EXPECT_EQ(grade_symbol(Grade::Brilliant), "!!");
    EXPECT_EQ(grade_symbol(Grade::Great), "!");
}

namespace {
const Position& fen_pos(const char* fen) {
    static std::optional<Position> p;
    p = *Position::from_fen(fen);
    return *p;
}
}  // namespace

TEST(Coach, SacrificeNeedsMaterialStillDownAfterTheReply) {
    // Greek gift: Bxh7+ Kxh7 gives a bishop for a pawn.
    const Position& greek = fen_pos("r1bq1rk1/pppn1ppp/4pn2/3p4/1b1P4/2NBPN2/PPPB1PPP/R2QK2R w KQ - 0 1");
    const std::vector<std::string> sac{"d3h7", "f6h7", "f3g5", "h7g5"};  // and more pieces go: still down
    EXPECT_TRUE(is_sacrifice(greek, sac));
    EXPECT_FALSE(is_sacrifice(greek, std::span(sac).first(2)));  // too short to be sure
    // Unknown reply: can't tell.
    EXPECT_FALSE(is_sacrifice(greek, std::span(sac).first(1)));
    // A trade is not a sacrifice: Qxd5+ Kxd5.
    const Position& trade = fen_pos("8/8/4k3/3q4/3Q4/8/8/4K3 w - - 0 1");
    EXPECT_FALSE(is_sacrifice(trade, std::vector<std::string>{"d4d5", "e6d5"}));
    // A quiet opening move is not either.
    EXPECT_FALSE(is_sacrifice(Position::start(), std::vector<std::string>{"e2e4", "e7e5"}));
}

TEST(Coach, SpecialGrades) {
    // A sacrifice that is (nearly) best is brilliant, unless the game was already decided.
    EXPECT_EQ(special_grade(Grade::Best, true, 0.1, std::nullopt), Grade::Brilliant);
    EXPECT_EQ(special_grade(Grade::Excellent, true, 0.1, std::nullopt), Grade::Brilliant);
    EXPECT_EQ(special_grade(Grade::Good, true, 0.1, std::nullopt), Grade::Good);
    EXPECT_EQ(special_grade(Grade::Best, true, 0.95, std::nullopt), Grade::Best);   // already winning easily
    EXPECT_EQ(special_grade(Grade::Best, true, -0.9, std::nullopt), Grade::Best);   // lost anyway
    // The only good move is great.
    EXPECT_EQ(special_grade(Grade::Best, false, 0.0, 0.3), Grade::Great);
    EXPECT_EQ(special_grade(Grade::Best, false, 0.0, 0.05), Grade::Best);
    EXPECT_EQ(special_grade(Grade::Excellent, false, 0.0, 0.3), Grade::Excellent);
}

TEST(Ranking, OnlyMoveIsGreatAndASacrificeIsBrilliant) {
    const Position& greek = fen_pos("r1bq1rk1/pppn1ppp/4pn2/3p4/1b1P4/2NBPN2/PPPB1PPP/R2QK2R w KQ - 0 1");
    SearchResult r;
    r.lines = {
        {.depth = 10, .multipv = 1, .score = Score::cp(150), .pv = {"d3h7", "f6h7", "f3g5", "h7g5"}},  // sacrifice, best
        {.depth = 10, .multipv = 2, .score = Score::cp(140), .pv = {"e1g1", "b4c3", "d2c3", "c7c5"}},
    };
    auto ranked = rank_moves(greek, r);
    EXPECT_EQ(ranked[0].grade, Grade::Brilliant);
    EXPECT_EQ(ranked[1].grade, Grade::Excellent);

    r.lines[0].pv = {"e1g1", "b4c3", "d2c3", "c7c5"};
    r.lines[1] = {.depth = 10, .multipv = 2, .score = Score::cp(-200), .pv = {"a2a3"}};
    ranked = rank_moves(greek, r);
    EXPECT_EQ(ranked[0].grade, Grade::Great);  // everything else is much worse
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
