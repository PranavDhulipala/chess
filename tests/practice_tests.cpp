// Track 13: practice scenarios, goals, handicaps, game modes and puzzle runs.
// Everything here runs against fakes (ManualEngine, ManualExecutor,
// ManualClock), except the scenario check at the end, which plays every
// scenario of data/scenarios.json with real engines: Stockfish for standard
// chess (needs CHESSCPP_STOCKFISH), our own engine for the variants.

#include <gtest/gtest.h>

#include <algorithm>
#include <condition_variable>
#include <cstdlib>
#include <cstdio>
#include <deque>
#include <fstream>
#include <iterator>
#include <filesystem>
#include <map>
#include <mutex>
#include <random>
#include <set>

#include "app/game_mode.hpp"
#include "app/handicap.hpp"
#include "app/json.hpp"
#include "app/lesson_controller.hpp"
#include "app/levels.hpp"
#include "app/practice.hpp"
#include "app/puzzle_run.hpp"
#include "app_test_support.hpp"
#include "core/notation.hpp"
#include "engine/uci_engine.hpp"
#include "search/own_engine.hpp"

using namespace chess;
using namespace std::chrono_literals;
using chess::testing::ManualEngine;
using chess::testing::ManualExecutor;

namespace {

Square sq(std::string_view name) { return *parse_square(name); }

Position fen(std::string_view f, Variant v = Variant::Standard) {
    auto p = Position::from_fen(f, v);
    EXPECT_TRUE(p) << f << ": " << (p ? "" : p.error());
    return p ? *p : Position::start();
}

std::string data_file(std::string_view name) { return std::string(CHESSCPP_DATA_DIR) + "/" + std::string(name); }

std::vector<Scenario> all_scenarios() {
    auto s = load_scenarios(data_file("scenarios.json"));
    EXPECT_TRUE(s) << (s ? "" : s.error());
    return s ? *s : std::vector<Scenario>{};
}

// Plays UCI moves through a tracker, returning its status after the last.
GoalStatus track(GoalTracker& t, Position& pos, std::initializer_list<std::string_view> moves) {
    for (const std::string_view uci : moves) {
        const auto m = parse_uci(pos, uci);
        EXPECT_TRUE(m) << uci;
        if (!m) break;
        const Position before = pos;
        pos.make_move(*m);
        t.on_move(before, *m, pos);
    }
    return t.status();
}

Move move(const Position& pos, std::string_view uci) {
    const auto m = parse_uci(pos, uci);
    EXPECT_TRUE(m) << uci;
    return m.value_or(Move{});
}

}  // namespace

// ---------------------------------------------------------------------------
// JSON
// ---------------------------------------------------------------------------

TEST(Json, ReadsTheValueTypes) {
    const auto j = parse_json(R"({"a": [1, 2.5, -3e2], "b": true, "c": null, "d": "x\"yé\n", "e": {}})");
    ASSERT_TRUE(j) << j.error();
    EXPECT_EQ((*j)["a"].items().size(), 3u);
    EXPECT_DOUBLE_EQ((*j)["a"].items()[1].number(), 2.5);
    EXPECT_EQ((*j)["a"].items()[2].integer(), -300);
    EXPECT_TRUE((*j)["b"].boolean());
    EXPECT_TRUE((*j)["c"].is_null());
    EXPECT_EQ((*j)["d"].string(), "x\"y\xC3\xA9\n");
    EXPECT_TRUE((*j)["e"].is_object());
    EXPECT_TRUE((*j)["missing"].is_null());
    EXPECT_EQ((*j)["missing"].string("fallback"), "fallback");
}

TEST(Json, ReportsWhereItBroke) {
    const auto j = parse_json("[1,\n  2,,]");
    ASSERT_FALSE(j);
    EXPECT_NE(j.error().find("line 2"), std::string::npos) << j.error();
    EXPECT_FALSE(parse_json("\"unterminated"));
    EXPECT_FALSE(parse_json("[1] 2"));
    EXPECT_FALSE(parse_json(std::string(200, '[')));  // too deep, not a stack overflow
}

// ---------------------------------------------------------------------------
// Goals
// ---------------------------------------------------------------------------

TEST(Goal, MaterialCountsPocketsToo) {
    EXPECT_EQ(material(Position::start(), Color::White), 39);
    EXPECT_EQ(material(fen("k7/8/8/8/8/8/8/K7[QNp] w - - 0 1", Variant::Crazyhouse), Color::White), 12);
}

TEST(Goal, TrappedPieces) {
    // The knight on h5 after g4: every square is covered.
    EXPECT_TRUE(is_trapped(fen("k7/6p1/8/4P2n/6P1/4P3/5P1P/K7 b - - 0 1"), sq("h5")));
    // Before g4 it is not even attacked.
    EXPECT_FALSE(is_trapped(fen("k7/6p1/8/4P2n/8/4P3/5PPP/K7 b - - 0 1"), sq("h5")));
    // Attacked, but f6 is free (no e5 pawn).
    EXPECT_FALSE(is_trapped(fen("k7/6p1/8/7n/6P1/4P3/5P1P/K7 b - - 0 1"), sq("h5")));
    // Kings, empty squares and pieces of the side not to move are never "trapped".
    EXPECT_FALSE(is_trapped(Position::start(), sq("e1")));
    EXPECT_FALSE(is_trapped(Position::start(), sq("e4")));
    EXPECT_FALSE(is_trapped(Position::start(), sq("b8")));
}

TEST(Goal, PreventPromotionFailsWhenThePawnQueens) {
    Position pos = fen("4k3/8/8/8/8/8/p7/4K3 w - - 0 1");
    GoalTracker t(Goal::prevent_promotion(10), Color::White, pos);
    EXPECT_EQ(track(t, pos, {"e1d2", "a2a1q"}), GoalStatus::Pending);  // it may still be captured
    EXPECT_EQ(track(t, pos, {"d2e3"}), GoalStatus::Failed);
    EXPECT_EQ(t.reason(), "the pawn promoted");
}

TEST(Goal, PreventPromotionAllowsTakingTheNewQueenAtOnce) {
    Position pos = fen("4k3/7p/8/8/8/8/pK6/8 b - - 0 1");  // h7 keeps it from being a bare-kings draw
    GoalTracker t(Goal::prevent_promotion(10), Color::White, pos);
    EXPECT_EQ(track(t, pos, {"a2a1q"}), GoalStatus::Pending);
    EXPECT_EQ(track(t, pos, {"b2a1"}), GoalStatus::Pending);
    EXPECT_EQ(t.reason(), "");  // achieved later (or never): the capture only cancels the promotion
}

TEST(Goal, PreventPromotionIsAchievedWhenThePawnFalls) {
    Position pos = fen("7k/8/8/8/p7/8/8/4K3 w - - 0 1");
    GoalTracker t(Goal::prevent_promotion(8), Color::White, pos);
    EXPECT_EQ(track(t, pos, {"e1d2", "a4a3", "d2c2", "a3a2", "c2b2", "h8g8", "b2a2"}), GoalStatus::Achieved);
    EXPECT_EQ(t.reason(), "no pawns left to promote");
}

TEST(Goal, HoldDrawIsAchievedAfterTheMoveLimit) {
    Position pos = fen("4k3/8/8/4P3/4K3/8/8/8 b - - 0 1");
    GoalTracker t(Goal::hold_draw(3), Color::Black, pos);
    EXPECT_EQ(track(t, pos, {"e8e7", "e4d5", "e7d7"}), GoalStatus::Pending);
    EXPECT_EQ(track(t, pos, {"e5e6", "d7e7"}), GoalStatus::Pending);  // three learner moves, but no reply yet
    EXPECT_EQ(track(t, pos, {"d5e5"}), GoalStatus::Achieved);
}

TEST(Goal, CheckmateWithinTheLimit) {
    Position pos = fen("7k/8/6K1/8/8/8/8/1Q6 w - - 0 1");
    GoalTracker t(Goal::checkmate(1), Color::White, pos);
    EXPECT_EQ(track(t, pos, {"b1b8"}), GoalStatus::Achieved);
    EXPECT_EQ(t.reason(), "checkmate");

    Position slow = fen("7k/8/6K1/8/8/8/8/1Q6 w - - 0 1");
    GoalTracker t2(Goal::checkmate(1), Color::White, slow);
    EXPECT_EQ(track(t2, slow, {"b1b2"}), GoalStatus::Failed);
}

TEST(Goal, CheckmateFailsOnStalemate) {
    Position pos = fen("7k/8/6K1/8/8/8/8/5Q2 w - - 0 1");
    GoalTracker t(Goal::checkmate(5), Color::White, pos);
    EXPECT_EQ(track(t, pos, {"f1f2"}), GoalStatus::Pending);
    Position stale = fen("7k/8/6K1/8/8/8/8/5Q2 w - - 0 1");
    GoalTracker t2(Goal::checkmate(5), Color::White, stale);
    EXPECT_EQ(track(t2, stale, {"f1f7"}), GoalStatus::Failed);  // stalemate
    EXPECT_EQ(t2.reason(), "the game is drawn");
}

TEST(Goal, TrapPieceFollowsThePieceAndSeesTheTrap) {
    Position pos = fen("k7/6p1/8/4P2n/8/4P3/5PPP/K7 w - - 0 1");
    GoalTracker t(Goal::trap_piece(sq("h5"), 3), Color::White, pos);
    EXPECT_EQ(track(t, pos, {"g2g4"}), GoalStatus::Achieved);
    EXPECT_EQ(t.reason(), "the piece is trapped");

    // The piece runs away: tracked to its new square, then the limit runs out.
    Position run = fen("k7/8/8/7n/8/8/6P1/K7 w - - 0 1");
    GoalTracker t2(Goal::trap_piece(sq("h5"), 2), Color::White, run);
    EXPECT_EQ(track(t2, run, {"g2g4", "h5f6"}), GoalStatus::Pending);
    EXPECT_EQ(track(t2, run, {"a1b1"}), GoalStatus::Failed);

    // Capturing it counts.
    Position take = fen("k7/8/8/7n/8/8/8/K5Q1 w - - 0 1");
    GoalTracker t3(Goal::trap_piece(sq("h5"), 3), Color::White, take);
    EXPECT_EQ(track(t3, take, {"a1b1", "h5f6", "g1g5", "a8b8", "g5f6"}), GoalStatus::Achieved);
    EXPECT_EQ(t3.reason(), "you won the piece");
}

TEST(Goal, TrapPieceNeedsAnOpponentPiece) {
    GoalTracker t(Goal::trap_piece(sq("e4"), 3), Color::White, Position::start());
    EXPECT_EQ(t.status(), GoalStatus::Failed);
}

TEST(Goal, WinMaterialWaitsForTheReply) {
    Position pos = fen("k7/8/8/3p4/4P3/8/8/K7 w - - 0 1");
    GoalTracker t(Goal::win_material(1, 3), Color::White, pos);
    EXPECT_EQ(track(t, pos, {"e4d5"}), GoalStatus::Pending);
    EXPECT_EQ(track(t, pos, {"a8b8"}), GoalStatus::Achieved);
}

TEST(Goal, ReachSquareAndSurvive) {
    Position pos = fen("k7/p7/8/8/8/8/P7/4K3 w - - 0 1");
    GoalTracker t(Goal::reach_square(sq("e3"), PieceType::King, 2), Color::White, pos);
    EXPECT_EQ(track(t, pos, {"e1e2", "a8b8", "e2e3"}), GoalStatus::Achieved);

    Position s = fen("k7/p7/8/8/8/8/P7/4K3 w - - 0 1");
    GoalTracker t2(Goal::survive(1), Color::White, s);
    EXPECT_EQ(track(t2, s, {"e1e2"}), GoalStatus::Pending);
    EXPECT_EQ(track(t2, s, {"a8b8"}), GoalStatus::Achieved);
}

TEST(Goal, AllOfNeedsEveryPart) {
    Position pos = fen("k7/6p1/8/4P2n/8/4P3/5PPP/K7 w - - 0 1");
    GoalTracker t(Goal::all_of({Goal::trap_piece(sq("h5"), 3), Goal::survive(2)}), Color::White, pos);
    EXPECT_EQ(track(t, pos, {"g2g4"}), GoalStatus::Pending);  // trapped, but two moves to survive
    EXPECT_EQ(track(t, pos, {"a8b8", "a1b1", "b8a8"}), GoalStatus::Achieved);
}

TEST(Goal, LineFollowsTheMoves) {
    Position pos = Position::start();
    GoalTracker t(Goal::play_line({"e2e4", "e7e5", "g1f3"}), Color::White, pos);
    EXPECT_EQ(t.next_line_move(), "e2e4");
    EXPECT_EQ(track(t, pos, {"e2e4", "e7e5"}), GoalStatus::Pending);
    EXPECT_EQ(t.next_line_move(), "g1f3");
    EXPECT_EQ(track(t, pos, {"g1f3"}), GoalStatus::Achieved);
    EXPECT_FALSE(t.next_line_move());
}

TEST(Goal, Describe) {
    EXPECT_EQ(Goal::checkmate(10).describe(), "Checkmate within 10 moves");
    EXPECT_EQ(Goal::trap_piece(sq("c8"), 1).describe(), "Trap or win the piece on c8 within 1 move");
    EXPECT_EQ(Goal::all_of({Goal::survive(3), Goal::win_material(3, 5)}).describe(),
              "Don't lose for 3 moves, and Win 3 points of material within 5 moves");
}

// ---------------------------------------------------------------------------
// Scenarios
// ---------------------------------------------------------------------------

TEST(Scenarios, FileLoadsWithEveryKindAsked) {
    const auto scenarios = all_scenarios();
    ASSERT_GE(scenarios.size(), 25u);
    std::map<std::string, int> per_category;
    for (const Scenario& s : scenarios) ++per_category[s.category];
    EXPECT_EQ(per_category["Stop the passed pawn"], 4);
    EXPECT_EQ(per_category["Trap a piece"], 6);
    EXPECT_EQ(per_category["Basic mates"], 3);
    EXPECT_GE(per_category["Hold the draw"], 3);
    EXPECT_EQ(per_category["Opening traps"], 7);
    EXPECT_GE(per_category["Variant puzzles"], 3);
    std::set<Variant> variants;
    for (const Scenario& s : scenarios) variants.insert(s.variant);
    EXPECT_GE(variants.size(), 4u);
}

TEST(Scenarios, BadFilesAreRejectedWithAReason) {
    const auto bad = [](std::string_view json) {
        auto r = parse_scenarios(json);
        EXPECT_FALSE(r) << json;
        return r ? std::string() : r.error();
    };
    EXPECT_NE(bad(R"([{"id":"x","name":"n","fen":"bad","goal":{"type":"survive","moves":3}}])").find("scenario 'x'"),
              std::string::npos);
    bad(R"([{"id":"x","name":"n","fen":"4k3/8/8/8/8/8/8/4K3 w - - 0 1","goal":{"type":"fly"}}])");
    bad(R"([{"id":"x","name":"n","fen":"4k3/8/8/8/8/8/8/4K3 w - - 0 1","goal":{"type":"line","line":["e2e4"]}}])");
    bad(R"([{"id":"x","name":"n","fen":"4k3/8/8/8/8/8/8/4K3 w - - 0 1","variant":"chaos","goal":{"type":"survive","moves":1}}])");
    bad(R"([{"id":"x","name":"n","fen":"4k3/8/8/8/8/8/8/4K3 w - - 0 1","goal":{"type":"trap_piece"}}])");
    bad(R"([{"id":"x","name":"n","fen":"4k3/8/8/8/8/8/8/4K3 w - - 0 1","goal":{"type":"survive","moves":1}},
            {"id":"x","name":"n","fen":"4k3/8/8/8/8/8/8/4K3 w - - 0 1","goal":{"type":"survive","moves":1}}])");
}

// ---------------------------------------------------------------------------
// PracticeController (fakes)
// ---------------------------------------------------------------------------

namespace {

Scenario scenario(std::string fen, Goal goal, Color learner = Color::White, Variant v = Variant::Standard) {
    Scenario s;
    s.id = "test";
    s.name = "test";
    s.fen = std::move(fen);
    s.goal = std::move(goal);
    s.learner = learner;
    s.variant = v;
    s.opponent.level = 3;
    return s;
}

struct Recorder final : PracticeListener {
    int changes = 0;
    std::vector<GoalStatus> finished;
    std::vector<std::string> errors;
    void practice_changed() override { ++changes; }
    void practice_finished(GoalStatus s, const std::string&) override { finished.push_back(s); }
    void practice_error(const std::string& m) override { errors.push_back(m); }
};

}  // namespace

TEST(PracticeController, AsksTheEngineAtTheScenarioLevelAndVariant) {
    ManualEngine engine;
    ManualExecutor executor;
    PracticeController pc(engine, executor);
    ASSERT_TRUE(pc.start(scenario("k7/8/8/8/8/8/8/K7[Q] w - - 0 1", Goal::survive(2), Color::White, Variant::Crazyhouse)));
    EXPECT_TRUE(pc.can_move());
    EXPECT_EQ(pc.play(move(pc.game().position(), "Q@d4")).verdict, PracticeVerdict::Accepted);
    EXPECT_TRUE(pc.busy());
    ASSERT_EQ(engine.pending(), 1u);
    EXPECT_EQ(engine.request().variant, Variant::Crazyhouse);
    EXPECT_EQ(engine.request().strength.skill_level, levels()[2].strength.skill_level);
    EXPECT_EQ(engine.request().movetime, levels()[2].movetime);
    engine.reply("a8b8");
    EXPECT_TRUE(pc.busy());  // the reply waits for the executor
    executor.drain();
    EXPECT_FALSE(pc.busy());
    EXPECT_EQ(pc.game().moves().size(), 2u);
}

TEST(PracticeController, ReachesTheGoalAndStopsTakingMoves) {
    ManualEngine engine;
    ManualExecutor executor;
    Recorder rec;
    PracticeController pc(engine, executor);
    pc.set_listener(&rec);
    ASSERT_TRUE(pc.start(scenario("7k/8/6K1/8/8/8/8/1Q6 w - - 0 1", Goal::checkmate(1))));
    const auto r = pc.play(move(pc.game().position(), "b1b8"));
    EXPECT_EQ(r.verdict, PracticeVerdict::Achieved);
    EXPECT_EQ(r.san, "Qb8#");
    EXPECT_EQ(engine.pending(), 0u);
    EXPECT_FALSE(pc.can_move());
    EXPECT_EQ(rec.finished, std::vector<GoalStatus>{GoalStatus::Achieved});
}

TEST(PracticeController, RejectsIllegalMovesAndFailsOnTheWrongPlan) {
    ManualEngine engine;
    ManualExecutor executor;
    PracticeController pc(engine, executor);
    ASSERT_TRUE(pc.start(scenario("7k/8/6K1/8/8/8/8/1Q6 w - - 0 1", Goal::checkmate(1))));
    EXPECT_EQ(pc.play(Move{sq("b1"), sq("h7"), PieceType::None, MoveFlag::Normal}).verdict, PracticeVerdict::Illegal);
    EXPECT_EQ(pc.play(move(pc.game().position(), "b1b2")).verdict, PracticeVerdict::Failed);
    pc.retry();
    EXPECT_EQ(pc.status(), GoalStatus::Pending);
    EXPECT_EQ(pc.game().moves().size(), 0u);
}

TEST(PracticeController, DropsARepliesFromAnEarlierAttempt) {
    ManualEngine engine;
    ManualExecutor executor;
    PracticeController pc(engine, executor);
    ASSERT_TRUE(pc.start(scenario("k7/p7/8/8/8/8/P7/K7 w - - 0 1", Goal::survive(3))));
    pc.play(move(pc.game().position(), "a1b1"));
    pc.retry();  // a new attempt while the engine thinks
    engine.reply("a8b8");
    executor.drain();
    EXPECT_EQ(pc.game().moves().size(), 0u);
    EXPECT_TRUE(pc.can_move());
}

TEST(PracticeController, ReportsEngineErrors) {
    ManualEngine engine;
    ManualExecutor executor;
    Recorder rec;
    PracticeController pc(engine, executor);
    pc.set_listener(&rec);
    ASSERT_TRUE(pc.start(scenario("k7/p7/8/8/8/8/P7/K7 w - - 0 1", Goal::survive(3))));
    pc.play(move(pc.game().position(), "a1b1"));
    engine.fail("engine crashed");
    executor.drain();
    EXPECT_FALSE(pc.busy());
    EXPECT_EQ(rec.errors, std::vector<std::string>{"engine crashed"});
}

TEST(PracticeController, OpponentMovesFirstWhenItIsItsTurn) {
    ManualEngine engine;
    ManualExecutor executor;
    PracticeController pc(engine, executor);
    ASSERT_TRUE(pc.start(scenario("k7/p7/8/8/8/8/P7/K7 w - - 0 1", Goal::survive(3), Color::Black)));
    EXPECT_TRUE(pc.busy());
    EXPECT_EQ(engine.pending(), 1u);
}

TEST(PracticeController, RefusesAVariantTheEngineCannotPlay) {
    struct StandardOnly final : IEngine {
        void search_async(SearchRequest, SearchCallback) override {}
        void stop() override {}
        void cancel_pending() override {}
    } engine;
    ManualExecutor executor;
    PracticeController pc(engine, executor);
    const auto r = pc.start(scenario("k7/p7/8/8/8/8/P7/K7 w - - 0 1", Goal::survive(3), Color::White, Variant::Atomic));
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().find("Atomic"), std::string::npos) << r.error();
}

TEST(PracticeController, LinesAnswerFromTheLineAndRejectWrongMoves) {
    ManualEngine engine;
    ManualExecutor executor;
    PracticeController pc(engine, executor, 300ms);
    ASSERT_TRUE(pc.start(scenario(Position::start().fen(), Goal::play_line({"e2e4", "e7e5", "g1f3"}))));
    EXPECT_EQ(pc.play(move(pc.game().position(), "d2d4")).verdict, PracticeVerdict::WrongMove);
    EXPECT_EQ(pc.game().moves().size(), 0u);  // not played: try again
    const auto h1 = pc.hint();
    ASSERT_TRUE(h1);
    EXPECT_EQ(h1->from, sq("e2"));
    EXPECT_FALSE(h1->to);
    const auto h2 = pc.hint();
    ASSERT_TRUE(h2);
    EXPECT_EQ(h2->san, "e4");
    EXPECT_EQ(pc.play(move(pc.game().position(), "e2e4")).verdict, PracticeVerdict::Accepted);
    EXPECT_EQ(engine.pending(), 0u);  // no engine for lines
    executor.drain();
    ASSERT_EQ(executor.delays().size(), 1u);
    EXPECT_EQ(executor.delays().front(), 300ms);
    EXPECT_EQ(pc.play(move(pc.game().position(), "g1f3")).verdict, PracticeVerdict::Achieved);
}

TEST(PracticeController, HintsFollowTheScenarioSolution) {
    ManualEngine engine;
    ManualExecutor executor;
    PracticeController pc(engine, executor);
    Scenario s = scenario("k7/6p1/8/4P2n/8/4P3/5PPP/K7 w - - 0 1", Goal::trap_piece(sq("h5"), 3));
    s.solution = {"g2g4"};
    ASSERT_TRUE(pc.start(s));
    EXPECT_EQ(pc.hint()->from, sq("g2"));
    EXPECT_EQ(pc.hint()->san, "g4");
    EXPECT_EQ(pc.play(move(pc.game().position(), "g2g4")).verdict, PracticeVerdict::Achieved);
    EXPECT_FALSE(pc.hint());  // over
}

TEST(PracticeController, RepetitionEndsAHoldingScenario) {
    ManualEngine engine;
    ManualExecutor executor;
    PracticeController pc(engine, executor);
    ASSERT_TRUE(pc.start(scenario("4k3/8/8/4P3/4K3/8/8/8 b - - 0 1", Goal::hold_draw(50), Color::Black)));
    for (int i = 0; i < 2 && pc.status() == GoalStatus::Pending; ++i) {
        pc.play(move(pc.game().position(), "e8d8"));
        engine.reply("e4d4");
        executor.drain();
        pc.play(move(pc.game().position(), "d8e8"));
        engine.reply("d4e4");
        executor.drain();
    }
    EXPECT_EQ(pc.status(), GoalStatus::Achieved);
    EXPECT_EQ(pc.reason(), "the game is drawn");
}

TEST(PracticeController, EveryOpeningTrapLinePlaysThrough) {
    ManualEngine engine;
    ManualExecutor executor;
    PracticeController pc(engine, executor);
    for (const Scenario& s : all_scenarios()) {
        const Goal* line = s.goal.find_line();
        if (!line) continue;
        SCOPED_TRACE(s.id);
        ASSERT_TRUE(pc.start(s));
        executor.drain();
        while (pc.status() == GoalStatus::Pending) {
            const std::size_t i = pc.game().moves().size();
            ASSERT_LT(i, line->line.size());
            ASSERT_TRUE(pc.can_move());
            ASSERT_NE(pc.play(move(pc.game().position(), line->line[i])).verdict, PracticeVerdict::WrongMove);
            executor.drain();
        }
        EXPECT_EQ(pc.status(), GoalStatus::Achieved);
        EXPECT_EQ(pc.game().moves().size(), line->line.size());
    }
}

// ---------------------------------------------------------------------------
// Handicaps
// ---------------------------------------------------------------------------

TEST(Handicap, PresetsRemoveThePiecesAndFixCastling) {
    const auto rook = HandicapBuilder(Color::White).preset(Handicap::Rook).build();
    ASSERT_TRUE(rook) << rook.error();
    EXPECT_EQ(rook->fen(), "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/1NBQKBNR w Kkq - 0 1");

    const auto queen = HandicapBuilder(Color::Black).preset(Handicap::Queen).build();
    ASSERT_TRUE(queen);
    EXPECT_EQ(queen->fen(), "rnb1kbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");

    const auto knights = HandicapBuilder(Color::White).preset(Handicap::TwoPieces).build();
    ASSERT_TRUE(knights);
    EXPECT_EQ(knights->fen(), "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/R1BQKB1R w KQkq - 0 1");

    const auto knight = HandicapBuilder(Color::White).preset(Handicap::Knight).build();
    ASSERT_TRUE(knight);
    EXPECT_EQ(material(*knight, Color::White), 36);
}

TEST(Handicap, PawnAndMoveGivesTheOtherSideTheFirstMove) {
    const auto pos = HandicapBuilder(Color::Black).preset(Handicap::PawnAndMove).build();
    ASSERT_TRUE(pos);
    EXPECT_EQ(pos->fen(), "rnbqkbnr/ppppp1pp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
    const auto white_gives = HandicapBuilder(Color::White).preset(Handicap::PawnAndMove).build();
    ASSERT_TRUE(white_gives);
    EXPECT_EQ(white_gives->side_to_move(), Color::Black);
    EXPECT_EQ(white_gives->at(sq("f2")), NoPiece);
}

TEST(Handicap, CustomRemovalsAndTheirLimits) {
    const auto both_rooks = HandicapBuilder(Color::White).remove(sq("a1")).remove(sq("h1")).build();
    ASSERT_TRUE(both_rooks);
    EXPECT_EQ(both_rooks->castling_rights() & (WhiteKingSide | WhiteQueenSide), 0);
    EXPECT_NE(both_rooks->castling_rights() & BlackKingSide, 0);

    const auto king = HandicapBuilder(Color::White).remove(sq("e1")).build();
    ASSERT_FALSE(king);
    EXPECT_NE(king.error().find("king"), std::string::npos);
    EXPECT_FALSE(HandicapBuilder(Color::White).remove(sq("e4")).build());
    EXPECT_FALSE(HandicapBuilder(Color::White, Position::start(Variant::Atomic)).preset(Handicap::Queen).build());

    // Removing a piece can't leave the side not to move in check: f7 gone opens e8-h5.
    const auto open = HandicapBuilder(Color::Black, fen("rnbqkbnr/pppppppp/8/7Q/8/8/PPPPPPPP/RNB1KBNR b KQkq - 0 1"))
                          .remove(sq("f7"))
                          .build();
    EXPECT_TRUE(open);  // Black to move and in check: legal
    const auto illegal = HandicapBuilder(Color::Black, fen("rnbqkbnr/pppppppp/8/7Q/8/8/PPPPPPPP/RNB1KBNR w KQkq - 0 1"))
                             .remove(sq("f7"))
                             .build();
    EXPECT_FALSE(illegal);  // White to move with Black in check
}

TEST(Handicap, Names) {
    EXPECT_EQ(parse_handicap("pawn-and-move"), Handicap::PawnAndMove);
    EXPECT_EQ(parse_handicap("nonsense"), std::nullopt);
    EXPECT_EQ(handicap_name(Handicap::Rook), "Rook odds");
}

// ---------------------------------------------------------------------------
// Game modes
// ---------------------------------------------------------------------------

TEST(GameMode, TimeControlPresetsAndSpeeds) {
    std::vector<std::string> labels;
    std::map<Speed, int> per_speed;
    for (const TimeControlPreset& p : time_control_presets()) {
        labels.emplace_back(p.label);
        ++per_speed[p.speed()];
        EXPECT_EQ(format_time_control(p.tc), p.label);
        EXPECT_EQ(parse_time_control(p.label), p.tc);
    }
    EXPECT_EQ(labels, (std::vector<std::string>{"1+0", "2+1", "3+0", "3+2", "5+0", "10+0", "15+10", "30+0"}));
    EXPECT_EQ(per_speed[Speed::Bullet], 2);
    EXPECT_EQ(per_speed[Speed::Blitz], 3);
    EXPECT_EQ(per_speed[Speed::Rapid], 2);
    EXPECT_EQ(per_speed[Speed::Classical], 1);
}

TEST(GameMode, ParsesTimeControls) {
    EXPECT_EQ(parse_time_control("0.5+0"), (TimeControl{30s, 0s}));
    EXPECT_FALSE(parse_time_control("3"));
    EXPECT_FALSE(parse_time_control("3+x"));
    EXPECT_FALSE(parse_time_control("0+2"));
    EXPECT_FALSE(parse_time_control("-1+2"));
    EXPECT_EQ(format_time_control(TimeControl{30s, 0s}), "0.5+0");
    EXPECT_EQ(format_time_control(TimeControl{}), "-");
}

TEST(GameMode, Validation) {
    EXPECT_TRUE(GameMode::vs_computer(5, Side::White, TimeControl{3min, 2s}).validate());
    EXPECT_FALSE(GameMode::vs_computer(0, Side::White).validate());
    EXPECT_FALSE(GameMode::variant_game(Variant::Standard, 5, Side::White).validate());
    EXPECT_TRUE(GameMode::variant_game(Variant::Crazyhouse, 5, Side::Random).validate());
    EXPECT_FALSE(GameMode::handicap_game(Handicap::None, 5, Side::White).validate());
    EXPECT_TRUE(GameMode::handicap_game(Handicap::Queen, 5, Side::Black).validate());
    EXPECT_FALSE(GameMode::practice("").validate());
    EXPECT_TRUE(GameMode::practice("mate-rook").validate());
    EXPECT_TRUE(GameMode::puzzle_run(3min).validate());
    EXPECT_FALSE(GameMode::puzzle_run(0min).validate());
    EXPECT_FALSE(GameMode::puzzle_run(3min, 0).validate());
    EXPECT_TRUE(GameMode::analysis(Variant::Atomic).validate());
    EXPECT_TRUE(GameMode::online(TimeControl{5min, 0s}).validate());
    EXPECT_FALSE(GameMode::online(TimeControl{}).validate());
    EXPECT_TRUE(GameMode::correspondence(3).validate());
    EXPECT_FALSE(GameMode::correspondence(30).validate());
    GameMode clocked_puzzles = GameMode::puzzles();
    clocked_puzzles.time = TimeControl{1min, 0s};
    EXPECT_FALSE(clocked_puzzles.validate());
}

TEST(GameMode, SidesAndStartPositions) {
    std::mt19937 rng(13);
    int white = 0;
    const GameMode random = GameMode::vs_computer(5, Side::Random);
    for (int i = 0; i < 200; ++i) white += random.resolve_side(rng) == Color::White;
    EXPECT_GT(white, 60);
    EXPECT_LT(white, 140);
    EXPECT_EQ(GameMode::vs_computer(5, Side::Black).resolve_side(rng), Color::Black);

    const auto c960 = GameMode::variant_game(Variant::Chess960, 5, Side::White).start_position(rng);
    ASSERT_TRUE(c960);
    EXPECT_EQ(c960->variant(), Variant::Chess960);
    const auto odds = GameMode::handicap_game(Handicap::Rook, 5, Side::Black).start_position(rng);
    ASSERT_TRUE(odds);
    EXPECT_EQ(odds->at(sq("a1")), NoPiece);
    EXPECT_EQ(GameMode::puzzles().start_position(rng)->fen(), Position::start().fen());
}

TEST(GameMode, ClockFromTheMode) {
    ManualClock time;
    ChessClock clock = GameMode::vs_computer(5, Side::White, TimeControl{3min, 2s}).make_clock(time);
    ASSERT_TRUE(clock.enabled());
    clock.start(Color::White);
    time.advance(10s);
    clock.press();
    EXPECT_EQ(clock.remaining(Color::White), 3min - 10s + 2s);
    EXPECT_FALSE(GameMode::analysis().make_clock(time).enabled());
}

TEST(GameMode, Describe) {
    EXPECT_EQ(GameMode::vs_computer(5, Side::White, TimeControl{3min, 2s}).describe(),
              "Blitz 3+2, Vs computer (level 5), you play White");
    EXPECT_EQ(GameMode::variant_game(Variant::ThreeCheck, 7, Side::Random).describe(),
              "Three-check vs computer (level 7), random side");
    EXPECT_EQ(GameMode::correspondence(3).describe(), "Correspondence, 3 days per move");
    EXPECT_EQ(GameMode::puzzle_run(5min).describe(), "Puzzle run, 5 min, 3 strikes");
}

// ---------------------------------------------------------------------------
// Puzzles and the puzzle run
// ---------------------------------------------------------------------------

namespace {

std::vector<Lesson> lesson_puzzles() {
    std::ifstream in(data_file("lessons.json"), std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto lessons = parse_lessons(text);
    EXPECT_TRUE(lessons) << (lessons ? "" : lessons.error());
    return lessons ? puzzles_from(*lessons) : std::vector<Lesson>{};
}

// The learner's first right move for a puzzle.
Move solution(const PuzzleRun& run) {
    const Lesson& l = *run.current();
    if (l.goal_mate) return *find_mate_in_one(run.position());
    return move(run.position(), l.line.front());
}

}  // namespace

TEST(PuzzleRun, LessonsGiveTacticsAndMates) {
    const auto puzzles = lesson_puzzles();
    EXPECT_GE(puzzles.size(), 10u);
    for (const Lesson& l : puzzles) EXPECT_TRUE(l.category == "Tactics" || l.category == "Checkmates") << l.name;
}

TEST(PuzzleRun, SolvesAndStrikes) {
    ManualClock time;
    PuzzleRun run(lesson_puzzles(), 3min, time);
    EXPECT_EQ(run.play(Move{}), PuzzleVerdict::Ignored);  // not started
    run.start();
    ASSERT_NE(run.current(), nullptr);
    EXPECT_EQ(run.play(solution(run)), PuzzleVerdict::Solved);
    EXPECT_EQ(run.solved(), 1);

    // A legal but wrong move is a strike, and the next puzzle comes up.
    const std::string before = run.current()->name;
    const Move right = solution(run);
    const auto legal = run.position().legal_moves();
    const Move wrong = *std::ranges::find_if(legal, [&](const Move& m) { return !(m == right); });
    EXPECT_EQ(run.play(Move{0, 63, PieceType::None, MoveFlag::Normal}), PuzzleVerdict::Illegal);
    EXPECT_EQ(run.play(wrong), PuzzleVerdict::Wrong);
    EXPECT_EQ(run.strikes(), 1);
    EXPECT_NE(run.current()->name, before);
}

TEST(PuzzleRun, ThreeStrikesEndIt) {
    ManualClock time;
    PuzzleRun run(lesson_puzzles(), 3min, time);
    run.start();
    for (int i = 0; i < 3; ++i) {
        const Move right = solution(run);
        const auto legal = run.position().legal_moves();
        run.play(*std::ranges::find_if(legal, [&](const Move& m) { return !(m == right); }));
    }
    EXPECT_TRUE(run.finished());
    EXPECT_EQ(run.current(), nullptr);
    EXPECT_EQ(run.play(Move{}), PuzzleVerdict::Ignored);
}

TEST(PuzzleRun, TimeRunsOut) {
    ManualClock time;
    PuzzleRun run(lesson_puzzles(), 1min, time);
    run.start();
    time.advance(30s);
    EXPECT_EQ(run.time_left(), 30s);
    EXPECT_FALSE(run.finished());
    time.advance(31s);
    EXPECT_TRUE(run.finished());
    EXPECT_EQ(run.time_left(), 0ms);
}

TEST(PuzzleRun, SolvingEveryPuzzleEndsTheRun) {
    ManualClock time;
    const auto puzzles = lesson_puzzles();
    PuzzleRun run(puzzles, 10min, time);
    run.start();
    while (!run.finished()) {
        const PuzzleVerdict v = run.play(solution(run));
        ASSERT_TRUE(v == PuzzleVerdict::Solved || v == PuzzleVerdict::Correct);
    }
    EXPECT_EQ(run.solved(), static_cast<int>(puzzles.size()));
    EXPECT_EQ(run.strikes(), 0);
}

// ---------------------------------------------------------------------------
// Every engine scenario, played out by real engines
// ---------------------------------------------------------------------------

namespace {

// Runs posted tasks on the test thread, as the UI thread would.
class BlockingExecutor final : public Executor {
public:
    void post(Task t) override {
        std::lock_guard lock(mutex_);
        tasks_.push_back(std::move(t));
        cv_.notify_all();
    }
    void post_after(std::chrono::milliseconds, Task t) override { post(std::move(t)); }
    // Runs the next task, waiting up to `timeout` for one.
    bool run_one(std::chrono::milliseconds timeout) {
        std::unique_lock lock(mutex_);
        if (!cv_.wait_for(lock, timeout, [&] { return !tasks_.empty(); })) return false;
        Task t = std::move(tasks_.front());
        tasks_.pop_front();
        lock.unlock();
        t();
        return true;
    }

private:
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<Task> tasks_;
};

std::optional<std::filesystem::path> stockfish() {
    const char* p = std::getenv("CHESSCPP_STOCKFISH");
    if (!p || !*p || !std::filesystem::exists(p)) return std::nullopt;
    return std::filesystem::path(p);
}

// A move that reaches a reach_square goal right now, if there is one. A
// goal-unaware engine that is winning anyway may shuffle instead of
// queening; a learner following the goal would not.
std::optional<std::string> reaching_move(const Scenario& s, const Position& pos) {
    if (s.goal.kind != GoalKind::ReachSquare) return std::nullopt;
    MoveList moves;
    pos.generate(moves);
    for (const Move& m : moves) {
        if (m.is_drop() || m.to != s.goal.square) continue;
        const PieceType lands = m.promotion != PieceType::None ? m.promotion : pos.at(m.from).type;
        if (lands == s.goal.piece) return to_uci(m);
    }
    return std::nullopt;
}

// Plays the learner's side with `learner` (full strength) against the
// scenario's opponent on `opponent`. Returns the final status.
GoalStatus play_out(const Scenario& s, IEngine& learner, IEngine& opponent, std::string& log) {
    BlockingExecutor executor;
    PracticeController pc(opponent, executor);
    Scenario fast = s;
    fast.opponent.movetime = 60ms;  // the level's strength, less thinking time
    if (auto ok = pc.start(fast); !ok) {
        log = ok.error();
        return GoalStatus::Failed;
    }
    for (int ply = 0; ply < 200 && pc.status() == GoalStatus::Pending; ++ply) {
        while (pc.busy())
            if (!executor.run_one(10s)) return log += " (opponent timed out)", GoalStatus::Failed;
        if (pc.status() != GoalStatus::Pending || !pc.can_move()) break;
        // The scenario's key moves first (while they are legal), then the engine.
        std::string best;
        const auto mine = pc.game().moves().size() / 2;
        if (mine < s.solution.size() && parse_uci(pc.game().position(), s.solution[mine])) {
            best = s.solution[mine];
        } else if (auto reach = reaching_move(s, pc.game().position())) {
            best = *reach;
        } else {
            SearchRequest r;
            r.fen = pc.game().position().fen();
            r.variant = s.variant;
            r.movetime = 150ms;
            best = learner.search(r).get().bestmove;
        }
        log += best + " ";
        const auto m = parse_uci(pc.game().position(), best);
        if (!m) return log += "(illegal)", GoalStatus::Failed;
        pc.play(*m);
    }
    log += "-> " + pc.reason();
    return pc.status();
}

}  // namespace

TEST(ScenarioCheck, EveryEngineScenarioIsAchievableAgainstItsOpponent) {
    const auto exe = stockfish();
    if (!exe) GTEST_SKIP() << "set CHESSCPP_STOCKFISH to play the scenarios out";
    auto sf_learner = UciEngine::start({.exe = *exe});
    auto sf_opponent = UciEngine::start({.exe = *exe});
    ASSERT_TRUE(sf_learner && sf_opponent);
    OwnEngine own_learner, own_opponent;
    for (const Scenario& s : all_scenarios()) {
        if (!s.uses_engine()) continue;
        const bool standard = (*sf_learner)->supports(s.variant);
        IEngine& learner = standard ? static_cast<IEngine&>(**sf_learner) : own_learner;
        IEngine& opponent = standard ? static_cast<IEngine&>(**sf_opponent) : own_opponent;
        std::string log;
        const GoalStatus status = play_out(s, learner, opponent, log);
        EXPECT_EQ(status, GoalStatus::Achieved) << s.id << ": " << log;
        std::printf("[ scenario ] %-24s %-10s %s\n", s.id.c_str(), standard ? "stockfish" : "own", log.c_str());
    }
}
