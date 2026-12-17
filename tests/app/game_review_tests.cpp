/**
 * @file game_review_tests.cpp
 * @brief Game review: grading one move from two analyses, move accuracy, and
 *        the summary of a whole game.
 */

#include <gtest/gtest.h>

#include "app/game_review.hpp"
#include "core/notation.hpp"

using namespace chess;

namespace {

// An analysis with one line per score: lines[0] is the best.
SearchResult analysis(std::string best, std::vector<std::pair<Score, std::vector<std::string>>> lines) {
    SearchResult r;
    r.bestmove = std::move(best);
    int n = 1;
    for (auto& [score, pv] : lines) r.lines.push_back({.depth = 10, .multipv = n++, .score = score, .pv = std::move(pv)});
    return r;
}

Move move(const Position& pos, const char* uci) { return *parse_uci(pos, uci); }

MoveReview graded(Grade g, double lost) {
    MoveReview r;
    r.feedback = {g, {}};
    r.win_lost = lost;
    return r;
}

}  // namespace

TEST(GameReview, TheBestMoveIsBestAndLosesNothing) {
    const Position start = Position::start();
    const auto pre = analysis("e2e4", {{Score::cp(30), {"e2e4", "e7e5"}}});
    const auto post = analysis("e7e5", {{Score::cp(-30), {"e7e5", "g1f3"}}});
    const auto r = review_move(start, move(start, "e2e4"), pre, post);
    ASSERT_TRUE(r);
    EXPECT_EQ(r->feedback.grade, Grade::Best);
    EXPECT_EQ(r->best_san, "e4");
    EXPECT_EQ(r->best_uci, "e2e4");
    EXPECT_NEAR(r->win_lost, 0.0, 1e-9);
    EXPECT_EQ(r->what_next, (std::vector<std::string>{"e7e5", "g1f3"}));
}

// A move that hangs material: a blunder, and "what happens" is the engine's punishing line.
TEST(GameReview, ABlunderKeepsTheLineThatPunishesIt) {
    const Position start = Position::start();
    const auto pre = analysis("e2e4", {{Score::cp(30), {"e2e4"}}});
    const auto post = analysis("e7e5", {{Score::cp(400), {"e7e5", "d1h5"}}});  // the opponent is 4 pawns up
    const auto r = review_move(start, move(start, "f2f3"), pre, post);
    ASSERT_TRUE(r);
    EXPECT_EQ(r->feedback.grade, Grade::Blunder);
    EXPECT_EQ(r->best_san, "e4");
    EXPECT_GT(r->win_lost, 0.3);
    EXPECT_EQ(r->what_next.front(), "e7e5");
}

TEST(GameReview, NoScoreNoReview) {
    const Position start = Position::start();
    const auto pre = analysis("e2e4", {{Score::cp(30), {"e2e4"}}});
    EXPECT_FALSE(review_move(start, move(start, "e2e4"), pre, SearchResult{}));
    EXPECT_FALSE(review_move(start, move(start, "e2e4"), SearchResult{}, pre));
}

TEST(GameReview, AccuracyFallsWithTheWinChanceLost) {
    EXPECT_NEAR(move_accuracy(0.0), 100.0, 0.01);
    EXPECT_GT(move_accuracy(0.02), 90.0);
    EXPECT_LT(move_accuracy(0.3), 60.0);
    EXPECT_GE(move_accuracy(2.0), 0.0);
    EXPECT_GT(move_accuracy(0.1), move_accuracy(0.2));
}

TEST(GameReview, TheSummaryCountsEachSideAndListsTheKeyMoments) {
    // Black moves first here (a game from a position): plies 0, 2 are Black's.
    const std::vector<std::optional<MoveReview>> plies{
        graded(Grade::Best, 0.0),     // Black
        graded(Grade::Blunder, 0.5),  // White
        graded(Grade::Great, 0.0),    // Black
        std::nullopt,                 // White, not graded
        graded(Grade::Mistake, 0.25), // Black
    };
    const ReviewSummary s = summarize(plies, Color::Black);
    const auto black = static_cast<std::size_t>(Color::Black);
    const auto white = static_cast<std::size_t>(Color::White);
    EXPECT_EQ(s.counts[black][static_cast<std::size_t>(Grade::Best)], 1);
    EXPECT_EQ(s.counts[black][static_cast<std::size_t>(Grade::Great)], 1);
    EXPECT_EQ(s.counts[black][static_cast<std::size_t>(Grade::Mistake)], 1);
    EXPECT_EQ(s.counts[white][static_cast<std::size_t>(Grade::Blunder)], 1);
    ASSERT_TRUE(s.accuracy[black] && s.accuracy[white]);
    EXPECT_NEAR(*s.accuracy[black], (100.0 + 100.0 + move_accuracy(0.25)) / 3, 0.01);
    EXPECT_NEAR(*s.accuracy[white], move_accuracy(0.5), 0.01);
    EXPECT_EQ(s.key_moments, (std::vector<std::size_t>{1, 2, 4}));
}

TEST(GameReview, ASideWithNoGradedMoveHasNoAccuracy) {
    const std::vector<std::optional<MoveReview>> plies{graded(Grade::Good, 0.05), std::nullopt};
    const ReviewSummary s = summarize(plies, Color::White);
    EXPECT_TRUE(s.accuracy[static_cast<std::size_t>(Color::White)]);
    EXPECT_FALSE(s.accuracy[static_cast<std::size_t>(Color::Black)]);
}
