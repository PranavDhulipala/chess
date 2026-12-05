// Track 7: GameController, the Qt-free game logic. Engines are ManualEngines
// (they answer when the test says so) and the executor is a queue the test
// drains, so every interleaving is spelled out.

#include <gtest/gtest.h>

#include "app/game_controller.hpp"
#include "app/switchable_engine.hpp"
#include "app_test_support.hpp"
#include "core/notation.hpp"

using namespace chess;
using namespace chess::testing;
using namespace std::chrono_literals;

namespace {

struct Recorder final : GameListener {
    std::vector<std::pair<GameState, GameState>> transitions;
    std::vector<Hint> hints;
    std::vector<std::size_t> feedback;
    std::vector<bool> draw_answers;
    std::vector<std::string> errors;
    int positions = 0;
    void state_changed(GameState from, GameState to) override { transitions.emplace_back(from, to); }
    void position_changed() override { ++positions; }
    void feedback_ready(std::size_t ply) override { feedback.push_back(ply); }
    void hint_ready(const Hint& h) override { hints.push_back(h); }
    void draw_answered(bool a) override { draw_answers.push_back(a); }
    void engine_error(const std::string& e) override { errors.push_back(e); }
};

struct Fixture : ::testing::Test {
    ManualEngine player, coach;
    ManualExecutor executor;
    ManualClock time;
    GameController gc{player, coach, executor, time};
    Recorder rec;

    Fixture() { gc.add_listener(&rec); }

    Move m(std::string_view uci) { return *parse_uci(gc.game().position(), uci); }
    void engine_replies(std::string uci = {}) {
        player.reply(std::move(uci));
        executor.drain();
    }
};

using Controller = Fixture;

}  // namespace

// --- the transition table -----------------------------------------------------

TEST(GameStateMachine, TransitionTable) {
    using S = GameState;
    EXPECT_TRUE(can_transition(S::Idle, S::PlayerToMove));
    EXPECT_TRUE(can_transition(S::Idle, S::EngineThinking));
    EXPECT_TRUE(can_transition(S::PlayerToMove, S::EngineThinking));
    EXPECT_TRUE(can_transition(S::PlayerToMove, S::CoachAnalysing));
    EXPECT_TRUE(can_transition(S::CoachAnalysing, S::PlayerToMove));
    EXPECT_TRUE(can_transition(S::EngineThinking, S::PlayerToMove));
    EXPECT_TRUE(can_transition(S::EngineThinking, S::GameOver));
    EXPECT_TRUE(can_transition(S::GameOver, S::PlayerToMove));  // undo
    EXPECT_TRUE(can_transition(S::GameOver, S::Idle));          // new game
    // The coach is consulted only on the player's turn.
    EXPECT_FALSE(can_transition(S::Idle, S::CoachAnalysing));
    EXPECT_FALSE(can_transition(S::EngineThinking, S::CoachAnalysing));
    EXPECT_FALSE(can_transition(S::GameOver, S::CoachAnalysing));
    // Staying put is not a transition.
    for (S s : {S::Idle, S::PlayerToMove, S::EngineThinking, S::CoachAnalysing, S::GameOver}) EXPECT_FALSE(can_transition(s, s));
}

TEST_F(Controller, EveryObservedTransitionIsInTheTable) {
    gc.new_game(Position::start(), Color::White);
    gc.hint();
    gc.play(m("e2e4"));
    engine_replies();
    gc.pause();
    gc.resume();
    gc.undo();
    gc.resign();
    gc.undo();
    ASSERT_FALSE(rec.transitions.empty());
    for (const auto& [from, to] : rec.transitions)
        EXPECT_TRUE(can_transition(from, to)) << to_string(from) << " -> " << to_string(to);
}

// --- starting --------------------------------------------------------------------

TEST_F(Controller, WhiteStartsOnTheirTurn) {
    gc.new_game(Position::start(), Color::White);
    EXPECT_EQ(gc.state(), GameState::PlayerToMove);
    EXPECT_EQ(player.pending(), 0u);
    EXPECT_EQ(coach.pending(), 1u);  // the coach looks at the start position
}

TEST_F(Controller, BlackWaitsForTheEngine) {
    gc.new_game(Position::start(), Color::Black);
    EXPECT_EQ(gc.state(), GameState::EngineThinking);
    ASSERT_EQ(player.pending(), 1u);
    EXPECT_EQ(player.request().fen, Position::start().fen());
    EXPECT_FALSE(gc.play(m("e2e4")));  // a legal move, but it's not my turn
}

// --- playing ---------------------------------------------------------------------

TEST_F(Controller, AfterMyMoveTheEngineIsAsked) {
    gc.new_game(Position::start(), Color::White);
    ASSERT_TRUE(gc.play(m("e2e4")));
    EXPECT_EQ(gc.state(), GameState::EngineThinking);
    ASSERT_EQ(player.pending(), 1u);
    EXPECT_EQ(player.request().fen, gc.game().position().fen());
    EXPECT_EQ(gc.notes().back().san, "e4");

    engine_replies("e7e5");
    EXPECT_EQ(gc.state(), GameState::PlayerToMove);
    EXPECT_EQ(gc.game().moves().size(), 2u);
    EXPECT_EQ(gc.notes().back().san, "e5");
}

TEST_F(Controller, TransitionsOfOneMove) {
    gc.new_game(Position::start(), Color::White);
    rec.transitions.clear();
    gc.play(m("d2d4"));
    engine_replies();
    using S = GameState;
    const std::vector<std::pair<S, S>> expected{{S::PlayerToMove, S::EngineThinking}, {S::EngineThinking, S::PlayerToMove}};
    EXPECT_EQ(rec.transitions, expected);
}

TEST_F(Controller, IllegalMoveIsRefused) {
    gc.new_game(Position::start(), Color::White);
    EXPECT_FALSE(gc.play(Move{make_square(4, 1), make_square(4, 4)}));  // e2e5
    EXPECT_EQ(gc.state(), GameState::PlayerToMove);
    EXPECT_EQ(player.pending(), 0u);
}

TEST_F(Controller, EngineMoveWaitsForTheMinimumDelay) {
    gc.new_game(Position::start(), Color::White);
    gc.play(m("e2e4"));
    player.reply("e7e5");
    executor.drain();
    ASSERT_FALSE(executor.delays().empty());
    EXPECT_EQ(executor.delays().back(), 450ms);  // the fake clock didn't move: wait the full delay
}

TEST_F(Controller, CheckmateEndsTheGame) {
    // Fool's mate, with the engine as White.
    gc.new_game(Position::start(), Color::Black);
    engine_replies("f2f3");
    gc.play(m("e7e5"));
    engine_replies("g2g4");
    ASSERT_TRUE(gc.play(m("d8h4")));
    EXPECT_EQ(gc.state(), GameState::GameOver);
    EXPECT_EQ(gc.end(), (GameEnd{Outcome::BlackWins, Ending::Checkmate}));
    EXPECT_EQ(player.pending(), 0u);
}

// --- threads and stale results ---------------------------------------------------

TEST_F(Controller, EngineCallbackOnlyPosts) {
    gc.new_game(Position::start(), Color::White);
    gc.play(m("e2e4"));
    player.reply("e7e5");  // "on the engine thread"
    EXPECT_EQ(gc.game().moves().size(), 1u) << "the callback must not touch the game; it posts";
    EXPECT_EQ(gc.state(), GameState::EngineThinking);
    executor.drain();
    EXPECT_EQ(gc.game().moves().size(), 2u);
}

TEST_F(Controller, StaleEngineMoveIsIgnored) {
    gc.new_game(Position::start(), Color::White);
    gc.play(m("e2e4"));
    player.reply("e7e5");  // the answer is queued...
    gc.undo();             // ...but the player takes the move back first
    executor.drain();
    EXPECT_EQ(gc.state(), GameState::PlayerToMove);
    EXPECT_TRUE(gc.game().moves().empty());
}

TEST_F(Controller, NewGameCancelsTheSearch) {
    gc.new_game(Position::start(), Color::Black);
    gc.new_game(Position::start(), Color::White);
    executor.drain();  // the cancelled search's error arrives and is ignored
    EXPECT_GE(player.cancels(), 1);
    EXPECT_EQ(gc.state(), GameState::PlayerToMove);
    EXPECT_TRUE(rec.errors.empty());
}

TEST_F(Controller, EngineErrorPausesTheGame) {
    gc.new_game(Position::start(), Color::Black);
    player.fail("engine: crashed");
    executor.drain();
    EXPECT_EQ(gc.state(), GameState::Idle);
    EXPECT_TRUE(gc.paused());
    ASSERT_EQ(rec.errors.size(), 1u);
    gc.resume();
    EXPECT_EQ(gc.state(), GameState::EngineThinking);
    EXPECT_EQ(player.pending(), 1u);
}

TEST_F(Controller, PauseDuringEngineSearch) {
    gc.new_game(Position::start(), Color::Black);
    gc.pause();
    executor.drain();
    EXPECT_EQ(gc.state(), GameState::Idle);
    EXPECT_TRUE(gc.paused());
    gc.resume();
    EXPECT_EQ(gc.state(), GameState::EngineThinking);
    engine_replies("e2e4");
    EXPECT_EQ(gc.state(), GameState::PlayerToMove);
}

// --- undo / redo -----------------------------------------------------------------

TEST_F(Controller, TakeBackReturnsToMyTurn) {
    gc.new_game(Position::start(), Color::White);
    gc.play(m("e2e4"));
    engine_replies("e7e5");
    ASSERT_TRUE(gc.undo());
    EXPECT_TRUE(gc.game().moves().empty());
    EXPECT_EQ(gc.state(), GameState::PlayerToMove);
    EXPECT_TRUE(gc.can_redo());

    ASSERT_TRUE(gc.redo());
    EXPECT_EQ(gc.game().moves().size(), 2u);
    EXPECT_EQ(gc.state(), GameState::PlayerToMove);
    EXPECT_EQ(player.pending(), 0u);
}

TEST_F(Controller, UndoWhileEngineThinks) {
    gc.new_game(Position::start(), Color::White);
    gc.play(m("e2e4"));
    ASSERT_TRUE(gc.undo());
    executor.drain();
    EXPECT_EQ(gc.state(), GameState::PlayerToMove);
    EXPECT_TRUE(gc.game().moves().empty());
}

TEST_F(Controller, UndoToStartWhenEngineIsWhite) {
    gc.new_game(Position::start(), Color::Black);
    engine_replies("e2e4");
    gc.play(m("e7e5"));
    engine_replies("g1f3");
    ASSERT_TRUE(gc.undo());  // back to after 1.e4
    EXPECT_EQ(gc.game().moves().size(), 1u);
    EXPECT_EQ(gc.state(), GameState::PlayerToMove);
    ASSERT_TRUE(gc.undo());  // nothing of mine left: back to the start, the engine moves again
    EXPECT_TRUE(gc.game().moves().empty());
    EXPECT_EQ(gc.state(), GameState::EngineThinking);
}

TEST_F(Controller, UndoAfterCheckmate) {
    gc.new_game(Position::start(), Color::Black);
    engine_replies("f2f3");
    gc.play(m("e7e5"));
    engine_replies("g2g4");
    gc.play(m("d8h4"));
    ASSERT_EQ(gc.state(), GameState::GameOver);
    ASSERT_TRUE(gc.undo());
    EXPECT_EQ(gc.state(), GameState::PlayerToMove);
    EXPECT_EQ(gc.end(), GameEnd{});
}

// --- the coach -------------------------------------------------------------------

TEST_F(Controller, HintWaitsForTheCoach) {
    gc.new_game(Position::start(), Color::White);
    gc.hint();
    EXPECT_EQ(gc.state(), GameState::CoachAnalysing);
    EXPECT_TRUE(gc.my_turn());  // the player may still move
    coach.reply("g1f3");
    executor.drain();
    EXPECT_EQ(gc.state(), GameState::PlayerToMove);
    ASSERT_EQ(rec.hints.size(), 1u);
    EXPECT_EQ(rec.hints[0].from, *parse_square("g1"));
    EXPECT_FALSE(rec.hints[0].to);
    gc.hint();  // the analysis is cached now: the second step comes at once
    ASSERT_EQ(rec.hints.size(), 2u);
    EXPECT_EQ(rec.hints[1].san, "Nf3");
}

TEST_F(Controller, CoachFailureLeavesCoachAnalysing) {
    gc.new_game(Position::start(), Color::White);
    gc.hint();
    coach.fail("engine: timeout");
    executor.drain();
    EXPECT_EQ(gc.state(), GameState::PlayerToMove);
    EXPECT_EQ(rec.errors.size(), 1u);
}

TEST_F(Controller, CoachGradesMyMove) {
    gc.new_game(Position::start(), Color::White);
    coach.reply("e2e4", Score::cp(30));  // the start position: best is e4
    executor.drain();
    gc.play(m("e2e4"));
    coach.reply("e7e5", Score::cp(-30));  // after e4, from Black's view
    executor.drain();
    ASSERT_EQ(rec.feedback, std::vector<std::size_t>{0});
    ASSERT_TRUE(gc.notes()[0].feedback);
    EXPECT_EQ(gc.notes()[0].feedback->grade, Grade::Best);
}

TEST_F(Controller, BlunderIsGraded) {
    gc.new_game(Position::start(), Color::White);
    coach.reply("e2e4", Score::cp(30));
    executor.drain();
    gc.play(m("f2f3"));
    coach.reply("e7e5", Score::cp(400));  // Black is winning now
    executor.drain();
    ASSERT_TRUE(gc.notes()[0].feedback);
    EXPECT_EQ(gc.notes()[0].feedback->grade, Grade::Blunder);
    EXPECT_EQ(gc.notes()[0].best_san, "e4");
}

// --- resign, draw offers ---------------------------------------------------------

TEST_F(Controller, Resign) {
    gc.new_game(Position::start(), Color::White);
    gc.resign();
    EXPECT_EQ(gc.state(), GameState::GameOver);
    EXPECT_EQ(gc.end(), (GameEnd{Outcome::BlackWins, Ending::Resignation}));
    EXPECT_FALSE(gc.play(m("e2e4")));
}

TEST(DrawOffers, EngineAcceptsUnlessBetter) {
    EXPECT_TRUE(accepts_draw(Score::cp(0)));
    EXPECT_TRUE(accepts_draw(Score::cp(-300)));
    EXPECT_FALSE(accepts_draw(Score::cp(200)));
    EXPECT_FALSE(accepts_draw(Score::mate(3)));
    EXPECT_TRUE(accepts_draw(Score::mate(-3)));
}

TEST_F(Controller, DrawAcceptedWhenTheEngineIsWorse) {
    gc.new_game(Position::start(), Color::White);
    gc.offer_draw();
    EXPECT_EQ(gc.state(), GameState::CoachAnalysing);
    coach.reply("e2e4", Score::cp(150));  // good for me, so bad for the engine
    executor.drain();
    EXPECT_EQ(rec.draw_answers, std::vector<bool>{true});
    EXPECT_EQ(gc.end(), (GameEnd{Outcome::Draw, Ending::DrawAgreed}));
}

TEST_F(Controller, DrawDeclinedWhenTheEngineIsBetter) {
    gc.new_game(Position::start(), Color::White);
    coach.reply("e2e4", Score::cp(-150));
    executor.drain();
    gc.offer_draw();
    EXPECT_EQ(rec.draw_answers, std::vector<bool>{false});
    EXPECT_EQ(gc.state(), GameState::PlayerToMove);
}

// --- clocks ----------------------------------------------------------------------

TEST_F(Controller, FlagFallLosesTheGame) {
    gc.set_settings({.level = 0, .time_control = {1min, 0s}});
    gc.new_game(Position::start(), Color::White);
    time.advance(59s);
    gc.tick();
    EXPECT_EQ(gc.state(), GameState::PlayerToMove);
    time.advance(2s);
    gc.tick();
    EXPECT_EQ(gc.state(), GameState::GameOver);
    EXPECT_EQ(gc.end(), (GameEnd{Outcome::BlackWins, Ending::Timeout}));
}

TEST_F(Controller, MovingAfterTheFlagFellIsRefused) {
    gc.set_settings({.level = 0, .time_control = {1min, 0s}});
    gc.new_game(Position::start(), Color::White);
    time.advance(61s);
    EXPECT_FALSE(gc.play(m("e2e4")));
    EXPECT_EQ(gc.end().ending, Ending::Timeout);
}

TEST_F(Controller, FlagAgainstALoneKingIsADraw) {
    gc.set_settings({.level = 0, .time_control = {1min, 0s}});
    // White (me) has a rook, Black only a king: if White's flag falls, Black can't win.
    gc.new_game(*Position::from_fen("4k3/8/8/8/8/8/8/R3K3 w - - 0 1"), Color::White);
    time.advance(2min);
    gc.tick();
    EXPECT_EQ(gc.end(), (GameEnd{Outcome::Draw, Ending::Timeout}));
}

TEST_F(Controller, ClockRunsForTheEngineToo) {
    gc.set_settings({.level = 10, .time_control = {3min, 2s}});
    gc.new_game(Position::start(), Color::White);
    time.advance(10s);
    gc.play(m("e2e4"));
    EXPECT_EQ(gc.clock().remaining(Color::White), 3min - 10s + 2s);
    EXPECT_EQ(gc.clock().active(), Color::Black);
    EXPECT_LE(player.request().movetime, 180s / 30) << "the engine must budget its clock";
    time.advance(5s);
    engine_replies("e7e5");
    EXPECT_EQ(gc.clock().remaining(Color::Black), 3min - 5s + 2s);
}

TEST_F(Controller, PauseStopsTheClock) {
    gc.set_settings({.level = 0, .time_control = {1min, 0s}});
    gc.new_game(Position::start(), Color::White);
    gc.pause();
    time.advance(10min);
    gc.tick();
    EXPECT_EQ(gc.state(), GameState::Idle);
    gc.resume();
    EXPECT_EQ(gc.state(), GameState::PlayerToMove);
    EXPECT_EQ(gc.clock().remaining(Color::White), 1min);
}

TEST(MatingMaterial, Basics) {
    EXPECT_FALSE(has_mating_material(*Position::from_fen("4k3/8/8/8/8/8/8/R3K3 w - - 0 1"), Color::Black));
    EXPECT_TRUE(has_mating_material(*Position::from_fen("4k3/8/8/8/8/8/8/R3K3 w - - 0 1"), Color::White));
    EXPECT_FALSE(has_mating_material(*Position::from_fen("4k3/8/8/8/8/8/8/2B1K3 w - - 0 1"), Color::White));
    EXPECT_TRUE(has_mating_material(*Position::from_fen("4k3/4p3/8/8/8/8/8/2N1K3 w - - 0 1"), Color::White));
    EXPECT_TRUE(has_mating_material(*Position::from_fen("4k3/8/8/8/8/8/8/2BBK3 w - - 0 1"), Color::White));
}

// --- loading games: review (Games panel), resume and end (online play) ---------

namespace {
Game game_of(std::initializer_list<std::string_view> moves) {
    Game g;
    for (auto uci : moves) EXPECT_TRUE(g.play_uci(uci)) << uci;
    return g;
}
}  // namespace

TEST_F(Controller, ReviewLoadsAFinishedGameWithoutAskingTheEngine) {
    const Game g = game_of({"f2f3", "e7e5", "g2g4", "d8h4"});  // fool's mate
    gc.review(g, Color::White, {Outcome::Ongoing, Ending::None});
    executor.drain();
    EXPECT_TRUE(gc.reviewing());
    EXPECT_EQ(gc.state(), GameState::GameOver);
    EXPECT_EQ(gc.end().ending, Ending::Checkmate);  // found on the board
    EXPECT_EQ(gc.game().moves().size(), 4u);
    EXPECT_EQ(player.pending(), 0u);
    EXPECT_FALSE(gc.can_undo()) << "loaded moves are not undoable commands";
}

TEST_F(Controller, ReviewKeepsTheStoredResultWhenTheBoardIsNotOver) {
    gc.review(game_of({"e2e4", "e7e5"}), Color::Black, {Outcome::WhiteWins, Ending::Resignation});
    EXPECT_EQ(gc.state(), GameState::GameOver);
    EXPECT_EQ(gc.end().outcome, Outcome::WhiteWins);
    gc.new_game(Position::start(), Color::White);
    EXPECT_FALSE(gc.reviewing());
}

TEST_F(Controller, ResumeContinuesFromTheLoadedPosition) {
    gc.resume_game(game_of({"e2e4"}), Color::White);  // Black (the engine) to move
    EXPECT_EQ(gc.state(), GameState::EngineThinking);
    ASSERT_EQ(player.pending(), 1u);
    EXPECT_EQ(player.request().fen, gc.game().position().fen());
    engine_replies("c7c5");
    EXPECT_EQ(gc.state(), GameState::PlayerToMove);
    EXPECT_TRUE(gc.play(m("g1f3")));
}

TEST_F(Controller, EndGameFromOutsideStopsTheEngineAndKeepsTheResult) {
    gc.new_game(Position::start(), Color::White);
    gc.play(m("e2e4"));
    ASSERT_EQ(player.pending(), 1u);
    gc.end_game({Outcome::WhiteWins, Ending::Resignation});
    EXPECT_EQ(gc.state(), GameState::GameOver);
    EXPECT_EQ(gc.end().ending, Ending::Resignation);
    if (player.pending() > 0) engine_replies("e7e5");  // too late: dropped
    EXPECT_EQ(gc.game().moves().size(), 1u);
    gc.end_game({Outcome::Draw, Ending::DrawAgreed});  // already over: ignored
    EXPECT_EQ(gc.end().outcome, Outcome::WhiteWins);
}

// --- SwitchableEngine: the GameController's one player engine, retargeted -------

TEST(SwitchableEngine, ForwardsToItsTargetAndCancelsTheOldOne) {
    ManualEngine a, b;
    SwitchableEngine sw;
    std::vector<std::string> results;
    auto collect = [&](SearchOutcome o) { results.push_back(o ? o->bestmove : "error: " + o.error()); };
    sw.search_async({.fen = Position::start().fen()}, collect);
    ASSERT_EQ(results.size(), 1u);  // no target: an error at once
    EXPECT_EQ(results[0], "error: no opponent engine");

    sw.set_target(&a);
    sw.search_async({.fen = Position::start().fen()}, collect);
    EXPECT_EQ(a.pending(), 1u);
    sw.set_target(&b);  // a's search is cancelled
    EXPECT_EQ(a.pending(), 0u);
    EXPECT_EQ(results.back(), "error: cancelled");
    sw.search_async({.fen = Position::start().fen()}, collect);
    b.reply("e2e4");
    EXPECT_EQ(results.back(), "e2e4");
}
