// Track 7: LessonController and move ranking (Qt-free).

#include <gtest/gtest.h>

#include "app/lesson_controller.hpp"
#include "app/ranking.hpp"
#include "app_test_support.hpp"
#include "core/notation.hpp"

using namespace chess;
using namespace chess::testing;

namespace {

Lesson line_lesson() {
    return {.category = "Openings", .name = "Italian", .fen = Position::start().fen(), .learner = Color::White,
            .line = {"e2e4", "e7e5", "g1f3", "b8c6", "f1c4"}, .goal_mate = false, .text = {}, .done = {}};
}

Lesson mate_lesson() {
    return {.category = "Mates", .name = "Back rank", .fen = "6k1/5ppp/8/8/8/8/8/R5K1 w - - 0 1", .learner = Color::White,
            .line = {}, .goal_mate = true, .text = {}, .done = {}};
}

struct Lessons : ::testing::Test, LessonListener {
    ManualExecutor executor;
    LessonController lc{{line_lesson(), mate_lesson()}, executor};
    std::vector<std::string> completed;
    int changes = 0;

    Lessons() { lc.set_listener(this); }
    void lesson_changed() override { ++changes; }
    void lesson_completed(const Lesson& l) override { completed.push_back(l.name); }
    Move m(std::string_view uci) { return *parse_uci(lc.game().position(), uci); }
};

}  // namespace

TEST_F(Lessons, FollowTheLine) {
    ASSERT_TRUE(lc.start(0));
    EXPECT_TRUE(lc.can_move());
    EXPECT_EQ(lc.play(m("e2e4")).verdict, LessonVerdict::Correct);
    EXPECT_TRUE(lc.busy()) << "the opponent answers after a pause";
    EXPECT_FALSE(lc.can_move());
    EXPECT_EQ(lc.play(m("d7d5")).verdict, LessonVerdict::Ignored);
    executor.drain();
    EXPECT_EQ(lc.game().moves().size(), 2u);
    EXPECT_TRUE(lc.can_move());
    EXPECT_EQ(lc.play(m("g1f3")).verdict, LessonVerdict::Correct);
    executor.drain();
    EXPECT_EQ(lc.play(m("f1c4")).verdict, LessonVerdict::Solved);
    EXPECT_TRUE(lc.done());
    EXPECT_EQ(completed, std::vector<std::string>{"Italian"});
}

TEST_F(Lessons, WrongMove) {
    lc.start(0);
    const auto r = lc.play(m("d2d4"));
    EXPECT_EQ(r.verdict, LessonVerdict::WrongMove);
    EXPECT_EQ(r.san, "d4");
    EXPECT_TRUE(lc.game().moves().empty());
    EXPECT_TRUE(lc.can_move());
}

TEST_F(Lessons, RestartDropsThePendingOpponentMove) {
    lc.start(0);
    lc.play(m("e2e4"));
    lc.start(0);  // restart before the opponent's reply is played
    executor.drain();
    EXPECT_TRUE(lc.game().moves().empty());
    EXPECT_TRUE(lc.can_move());
}

TEST_F(Lessons, MateInOne) {
    ASSERT_TRUE(lc.start(1));
    const auto check = lc.play(m("a1a7"));
    EXPECT_EQ(check.verdict, LessonVerdict::NotMate);
    const auto mate = lc.play(m("a1a8"));
    EXPECT_EQ(mate.verdict, LessonVerdict::Solved);
    EXPECT_EQ(mate.san, "Ra8#");
    EXPECT_TRUE(lc.done());
}

TEST_F(Lessons, HintsInTwoSteps) {
    lc.start(1);
    const auto h1 = lc.hint();
    ASSERT_TRUE(h1);
    EXPECT_EQ(h1->from, *parse_square("a1"));
    EXPECT_FALSE(h1->to);
    const auto h2 = lc.hint();
    ASSERT_TRUE(h2 && h2->to);
    EXPECT_EQ(*h2->to, *parse_square("a8"));
    EXPECT_EQ(h2->san, "Ra8#");
}

TEST_F(Lessons, StopAndBadIndex) {
    EXPECT_FALSE(lc.start(7));
    lc.start(0);
    lc.stop();
    EXPECT_FALSE(lc.active());
    EXPECT_FALSE(lc.can_move());
}

TEST(MateInOne, FindsIt) {
    const auto pos = Position::from_fen("6k1/5ppp/8/8/8/8/8/R5K1 w - - 0 1");
    const auto m = find_mate_in_one(*pos);
    ASSERT_TRUE(m);
    EXPECT_EQ(to_uci(*m), "a1a8");
    EXPECT_FALSE(find_mate_in_one(Position::start()));
}

TEST(Ranking, BestFirstThenUnscored) {
    const Position pos = Position::start();
    SearchResult r;
    r.lines = {
        {.depth = 10, .multipv = 1, .score = Score::cp(40), .pv = {"e2e4"}},
        {.depth = 10, .multipv = 2, .score = Score::cp(-250), .pv = {"f2f3"}},
        {.depth = 10, .multipv = 3, .score = Score::cp(35), .pv = {"d2d4"}},
        {.depth = 10, .multipv = 4, .score = Score::cp(30), .pv = {"e2e4"}},  // duplicate: ignored
        {.depth = 10, .multipv = 5, .score = Score::cp(0), .pv = {"e2e5"}},   // illegal: ignored
    };
    const auto ranked = rank_moves(pos, r);
    ASSERT_EQ(ranked.size(), 20u);  // every legal move is listed
    EXPECT_EQ(to_uci(ranked[0].move), "e2e4");
    EXPECT_EQ(ranked[0].grade, Grade::Best);
    EXPECT_EQ(to_uci(ranked[1].move), "d2d4");
    EXPECT_EQ(to_uci(ranked[2].move), "f2f3");
    EXPECT_EQ(ranked[2].grade, Grade::Blunder);
    EXPECT_FALSE(ranked[3].score.has_value());
}
