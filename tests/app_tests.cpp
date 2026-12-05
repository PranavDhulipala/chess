// Tests for the app layer: the coach's grading rules.

#include "app/coach.hpp"
#include "app/levels.hpp"
#include "harness.hpp"

using namespace chess;

TEST_CASE("coach: centipawns and win chance") {
    CHECK_EQ(to_centipawns(Score::cp(42)), 42);
    CHECK(to_centipawns(Score::mate(1)) > to_centipawns(Score::mate(5)));
    CHECK(to_centipawns(Score::mate(5)) > 5'000);
    CHECK(to_centipawns(Score::mate(-2)) < to_centipawns(Score::cp(-3000)));
    CHECK(win_chance(0) == 0.0);
    CHECK(win_chance(300) > 0.4 && win_chance(300) < 0.6);
    CHECK(win_chance(-300) == -win_chance(300));
}

TEST_CASE("coach: thresholds") {
    CHECK(classify(0.5, true) == Grade::Best);
    CHECK(classify(0.05, false) == Grade::Good);
    CHECK(classify(0.15, false) == Grade::Inaccuracy);
    CHECK(classify(0.25, false) == Grade::Mistake);
    CHECK(classify(0.35, false) == Grade::Blunder);
}

TEST_CASE("coach: ordinary moves") {
    // Equal before, equal after: fine.
    CHECK(assess_move(Score::cp(20), Score::cp(-15), false).grade == Grade::Good);
    // Equal before, opponent +3 after: we hung a piece.
    CHECK(assess_move(Score::cp(20), Score::cp(300), false).grade == Grade::Blunder);
    // Already +9: dropping to +7 is not a blunder.
    CHECK(assess_move(Score::cp(900), Score::cp(-700), false).grade == Grade::Good);
}

TEST_CASE("coach: allowing mate is a blunder even when already losing") {
    // The game this rule came from: down a lot, then a move that allows mate in 1.
    const auto fb = assess_move(Score::cp(-600), Score::mate(1), false);
    CHECK(fb.grade == Grade::Blunder);
    CHECK(fb.note.find("checkmate in 1") != std::string::npos);
}

TEST_CASE("coach: making a mate faster") {
    CHECK(assess_move(Score::mate(-5), Score::mate(1), false).grade == Grade::Blunder);
    CHECK(assess_move(Score::mate(-5), Score::mate(3), false).grade == Grade::Mistake);
    // Best defence: still mated in 5 (now counted from the opponent's side). Nothing worse.
    CHECK(assess_move(Score::mate(-5), Score::mate(5), false).grade == Grade::Good);
}

TEST_CASE("coach: missing a forced mate") {
    const auto fb = assess_move(Score::mate(2), Score::cp(-800), false);
    CHECK(fb.grade == Grade::Mistake);
    // Still mating, just slower: no penalty from the mate rules.
    CHECK(assess_move(Score::mate(2), Score::mate(-3), false).grade == Grade::Good);
    // Delivering mate (opponent is mated): fine.
    CHECK(assess_move(Score::mate(1), Score::mate(0), false).grade == Grade::Good);
}

TEST_CASE("coach: position description") {
    CHECK_EQ(describe_position(Score::cp(-200)), std::string("you are clearly better"));
    CHECK_EQ(describe_position(Score::cp(10)), std::string("roughly equal"));
    CHECK_EQ(describe_position(Score::mate(0)), std::string("you are delivering mate"));
    CHECK_EQ(describe_position(Score::mate(2)), std::string("you are getting mated"));
}

TEST_CASE("levels: eleven, weakest first") {
    CHECK_EQ(levels().size(), std::size_t{11});
    CHECK(levels().front().strength.skill_level == 0);
    CHECK(!levels().back().strength.elo.has_value());
}

int main() { return harness::run_all_tests(); }
