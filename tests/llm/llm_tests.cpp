/**
 * @file llm_tests.cpp
 * @brief The language model's side of strategies (src/llm): reading its
 *        answers, the planner's check-and-retry loop, the judge and the
 *        commentator.
 *
 * The model is a fake that answers from a script.
 */
#include <gtest/gtest.h>

#include <deque>

#include "app_test_support.hpp"
#include "app/coach.hpp"
#include "core/notation.hpp"
#include "llm/board_text.hpp"
#include "llm/commentary.hpp"
#include "llm/judge.hpp"
#include "llm/planner.hpp"
#include "llm/strategy_json.hpp"

using namespace chess;
using namespace chess::llm;
using namespace chess::testing;

namespace {

Square sq(std::string_view name) { return *parse_square(name); }

// Answers each chat with the next scripted reply, and remembers the chats.
struct ScriptedModel : ILanguageModel {
    std::deque<ChatResult> replies;
    std::vector<ChatRequest> requests;
    void chat_async(ChatRequest request, std::function<void(ChatResult)> done) override {
        requests.push_back(std::move(request));
        ChatResult r = replies.empty() ? ChatResult(std::unexpected("no reply scripted")) : replies.front();
        if (!replies.empty()) replies.pop_front();
        done(std::move(r));
    }
};

const char* RookOut = R"({"understood": "rook out first", "impossible": "", "summary": "Lift the a1 rook to a3.",
  "always": [], "steps": [{"label": "Rook out", "moves": 0, "rules": [{"kind": "reach", "piece": "a1", "square": "a3"}]}]})";

}  // namespace

TEST(StrategyJson, ReadsEveryKindOfRule) {
    const auto p = parse_strategy(R"({"understood": "u", "impossible": "", "summary": "s",
      "always": [{"kind": "keep", "piece": "d1"}],
      "steps": [{"label": "one", "moves": 4, "rules": [
         {"kind": "only", "types": ["pawn", "rook"]},
         {"kind": "capture", "piece": "d8", "types": []},
         {"kind": "approach", "piece": "e8", "radius": 2, "count": 3},
         {"kind": "castle", "castle": "queen"},
         {"kind": "fuzzy", "idea": "be wild"}]}]})", Color::White);
    ASSERT_TRUE(p) << p.error();
    const Strategy& s = p->strategy;
    ASSERT_EQ(s.always.size(), 1u);
    EXPECT_EQ(s.always[0].kind, RuleKind::Keep);
    EXPECT_EQ(s.always[0].piece, sq("d1"));
    ASSERT_EQ(s.steps.size(), 1u);
    EXPECT_EQ(s.steps[0].moves, 4);
    const auto& r = s.steps[0].rules;
    ASSERT_EQ(r.size(), 5u);
    EXPECT_EQ(r[0].types, type_bit(PieceType::Pawn) | type_bit(PieceType::Rook));
    EXPECT_EQ(r[1].types, AllPieceTypes);  // none given: any piece hunts
    EXPECT_EQ(r[2].types, PiecesNotPawns);
    EXPECT_EQ(r[2].radius, 2);
    EXPECT_EQ(r[3].castle, 2);
    EXPECT_EQ(r[4].idea, "be wild");
}

TEST(StrategyJson, SaysWhatIsWrong) {
    EXPECT_FALSE(parse_strategy("not json", Color::White));
    const auto bad_kind = parse_strategy(R"({"steps": [{"rules": [{"kind": "attack"}]}]})", Color::White);
    ASSERT_FALSE(bad_kind);
    EXPECT_NE(bad_kind.error().find("unknown kind 'attack'"), std::string::npos);
    const auto bad_square = parse_strategy(R"({"steps": [{"rules": [{"kind": "reach", "piece": "z9"}]}]})", Color::White);
    ASSERT_FALSE(bad_square);
    EXPECT_NE(bad_square.error().find("z9"), std::string::npos);
}

TEST(BoardText, ListsPiecesAndMoves) {
    const std::string t = board_text(Position::start(), Color::White);
    EXPECT_NE(t.find("You play White"), std::string::npos);
    EXPECT_NE(t.find("rook: a1 h1"), std::string::npos);
    EXPECT_NE(t.find("Nf3"), std::string::npos);
}

TEST(Planner, AGoodAnswerBecomesAProposal) {
    ScriptedModel model;
    ManualExecutor executor;
    Planner planner(model, nullptr, executor);
    model.replies.emplace_back(RookOut);
    std::optional<PlanOutcome> got;
    planner.plan(Position::start(), Color::White, "get my rook out first", [&](PlanOutcome o) { got = std::move(o); });
    executor.drain();
    ASSERT_TRUE(got);
    ASSERT_TRUE(*got) << got->error();
    EXPECT_EQ((*got)->attempts, 1);
    EXPECT_EQ((*got)->strategy.text, "get my rook out first");
    EXPECT_EQ((*got)->moves_now, 1u);  // a2-a4 is the only way
    EXPECT_NE((*got)->plain.find("the rook on a1 to a3"), std::string::npos);
    // The model saw the board and the words.
    ASSERT_EQ(model.requests.size(), 1u);
    EXPECT_NE(model.requests[0].messages.back().content.find("get my rook out first"), std::string::npos);
    EXPECT_FALSE(model.requests[0].json_schema.empty());
}

TEST(Planner, TheBoardSendsAWrongAnswerBackToBeFixed) {
    ScriptedModel model;
    ManualExecutor executor;
    Planner planner(model, nullptr, executor);
    model.replies.emplace_back(R"({"understood": "", "impossible": "", "summary": "", "always": [],
      "steps": [{"label": "x", "moves": 0, "rules": [{"kind": "reach", "piece": "e4", "square": "e5"}]}]})");
    model.replies.emplace_back(RookOut);
    std::optional<PlanOutcome> got;
    planner.plan(Position::start(), Color::White, "rook out", [&](PlanOutcome o) { got = std::move(o); });
    executor.drain();
    ASSERT_TRUE(got && *got);
    EXPECT_EQ((*got)->attempts, 2);
    ASSERT_EQ(model.requests.size(), 2u);
    const std::string& feedback = model.requests[1].messages.back().content;
    EXPECT_NE(feedback.find("no piece on e4"), std::string::npos);
}

TEST(Planner, GivesUpAfterTooManyWrongAnswersAndPassesOnImpossible) {
    ScriptedModel model;
    ManualExecutor executor;
    Planner planner(model, nullptr, executor);
    planner.max_attempts = 2;
    model.replies.emplace_back("nonsense");
    model.replies.emplace_back("still nonsense");
    std::optional<PlanOutcome> got;
    planner.plan(Position::start(), Color::White, "x", [&](PlanOutcome o) { got = std::move(o); });
    executor.drain();
    ASSERT_TRUE(got);
    EXPECT_FALSE(*got);

    model.replies.emplace_back(R"({"understood": "", "impossible": "Black has no queen to hunt.", "summary": "", "always": [], "steps": []})");
    got.reset();
    planner.plan(Position::start(), Color::White, "hunt the queen", [&](PlanOutcome o) { got = std::move(o); });
    executor.drain();
    ASSERT_TRUE(got && !*got);
    EXPECT_EQ(got->error(), "Black has no queen to hunt.");

    // Impossible wins even when the model also wrote steps.
    model.replies.emplace_back(R"({"understood": "resign", "impossible": "Resigning isn't a move.", "summary": "", "always": [],
        "steps": [{"label": "Resign", "moves": 0, "rules": [{"kind": "fuzzy", "idea": "resign"}]}]})");
    got.reset();
    planner.plan(Position::start(), Color::White, "resign first", [&](PlanOutcome o) { got = std::move(o); });
    executor.drain();
    ASSERT_TRUE(got && !*got);
    EXPECT_EQ(got->error(), "Resigning isn't a move.");
}

// The model keeps naming a square the bishop can never reach: after the last
// try the board drops just those rules and keeps the rest of the plan.
TEST(Planner, TheLastAnswerKeepsWhatTheBoardCanPlay) {
    ScriptedModel model;
    ManualExecutor executor;
    Planner planner(model, nullptr, executor);
    planner.max_attempts = 2;
    const char* stubborn = R"({"understood": "rooks and bishops", "impossible": "", "summary": "",
      "always": [{"kind": "only", "types": ["rook", "bishop", "pawn"]}],
      "steps": [{"label": "Out", "moves": 0, "rules": [{"kind": "reach", "piece": "a1", "square": "a3"}]},
                {"label": "Centre", "moves": 0, "rules": [{"kind": "reach", "piece": "c1", "square": "d3"}]}]})";
    model.replies.emplace_back(stubborn);
    model.replies.emplace_back(stubborn);
    std::optional<PlanOutcome> got;
    planner.plan(Position::start(), Color::White, "only rooks and bishops", [&](PlanOutcome o) { got = std::move(o); });
    executor.drain();
    ASSERT_TRUE(got);
    ASSERT_TRUE(*got) << got->error();
    EXPECT_EQ((*got)->dropped, 1);
    EXPECT_EQ((*got)->strategy.always.size(), 1u);
    ASSERT_EQ((*got)->strategy.steps.size(), 1u);  // "Centre" had nothing left
    EXPECT_EQ((*got)->strategy.steps[0].label, "Out");
}

// "Don't use the bishops": the model puts Keep rules in a last step with no
// goal and no length. That means "from now on", so they become `always` rules.
TEST(Planner, AnOpenEndedLastStepOfConstraintsHoldsThroughout) {
    ScriptedModel model;
    ManualExecutor executor;
    Planner planner(model, nullptr, executor);
    model.replies.emplace_back(R"({"understood": "no bishops", "impossible": "", "summary": "", "always": [],
      "steps": [{"label": "Avoid bishops", "moves": 0, "rules": [{"kind": "keep", "piece": "c1"}, {"kind": "keep", "piece": "f1"}]}]})");
    std::optional<PlanOutcome> got;
    planner.plan(Position::start(), Color::White, "do not use bishops", [&](PlanOutcome o) { got = std::move(o); });
    executor.drain();
    ASSERT_TRUE(got);
    ASSERT_TRUE(*got) << got->error();
    EXPECT_EQ((*got)->attempts, 1);
    EXPECT_EQ((*got)->strategy.always.size(), 2u);
    EXPECT_TRUE((*got)->strategy.steps.empty());
}

// The model answers on its own thread, whenever it likes. The planner hands
// the answer to the executor (the UI thread), and drops answers for a plan
// that was cancelled or replaced meanwhile.
TEST(Planner, AnswersArriveOnTheExecutorAndStaleOnesAreDropped) {
    ScriptedModel model;
    ManualExecutor executor;
    Planner planner(model, nullptr, executor);

    model.replies.emplace_back(RookOut);
    std::optional<PlanOutcome> got;
    planner.plan(Position::start(), Color::White, "rook out", [&](PlanOutcome o) { got = std::move(o); });
    EXPECT_FALSE(got);  // the model answered at once, but the answer waits for the executor
    EXPECT_TRUE(planner.busy());
    executor.drain();
    EXPECT_TRUE(got);
    EXPECT_FALSE(planner.busy());

    model.replies.emplace_back(RookOut);
    got.reset();
    planner.plan(Position::start(), Color::White, "rook out", [&](PlanOutcome o) { got = std::move(o); });
    planner.cancel();
    executor.drain();
    EXPECT_FALSE(got);  // cancelled: never called

    model.replies.emplace_back(RookOut);
    model.replies.emplace_back(RookOut);
    int first_calls = 0;
    got.reset();
    planner.plan(Position::start(), Color::White, "first", [&](PlanOutcome) { ++first_calls; });
    planner.plan(Position::start(), Color::White, "second", [&](PlanOutcome o) { got = std::move(o); });
    executor.drain();
    EXPECT_EQ(first_calls, 0);  // replaced: its answer is dropped
    ASSERT_TRUE(got && *got);
    EXPECT_EQ((*got)->strategy.text, "second");
}

TEST(Planner, AnAnswerAfterThePlannerIsGoneIsIgnored) {
    struct LateModel : ILanguageModel {
        std::function<void(ChatResult)> pending;
        void chat_async(ChatRequest, std::function<void(ChatResult)> done) override { pending = std::move(done); }
    } model;
    ManualExecutor executor;
    bool called = false;
    {
        Planner planner(model, nullptr, executor);
        planner.plan(Position::start(), Color::White, "rook out", [&](PlanOutcome) { called = true; });
    }
    model.pending(ChatResult(RookOut));  // must not touch the destroyed planner
    executor.drain();
    EXPECT_FALSE(called);
    EXPECT_EQ(executor.pending(), 0u);
}

TEST(Planner, StockfishSaysWhatItCosts) {
    ScriptedModel model;
    ManualExecutor executor;
    ManualEngine engine;
    Planner planner(model, &engine, executor);
    model.replies.emplace_back(RookOut);
    std::optional<PlanOutcome> got;
    planner.plan(Position::start(), Color::White, "rook out", [&](PlanOutcome o) { got = std::move(o); });
    executor.drain();
    ASSERT_EQ(engine.pending(), 1u);  // first: the best move overall
    EXPECT_TRUE(engine.request().searchmoves.empty());
    engine.reply("e2e4", Score::cp(30));
    executor.drain();
    ASSERT_EQ(engine.pending(), 1u);  // then: the best move that follows the plan
    EXPECT_EQ(engine.request().searchmoves, std::vector<std::string>{"a2a4"});
    engine.reply("a2a4", Score::cp(-20));
    executor.drain();
    ASSERT_TRUE(got && *got);
    EXPECT_EQ((*got)->best_move, "e4");
    EXPECT_EQ((*got)->plan_move, "a4");
    ASSERT_TRUE((*got)->cost);
    EXPECT_DOUBLE_EQ(*(*got)->cost, win_chance(30) - win_chance(-20));  // the win chance given up
}

TEST(Judge, KeepsOnlyCandidatesItNamed) {
    const Position start = Position::start();
    const std::vector<Move> candidates{*parse_uci(start, "e2e4"), *parse_uci(start, "g1f3")};
    EXPECT_EQ(read_judgement(start, R"({"why": "", "moves": ["Nf3", "Qh5", "e4", "Nf3"]})", candidates).size(), 2u);
    ScriptedModel model;
    model.replies.emplace_back(R"({"why": "", "moves": ["Bb5"]})");  // not a candidate: then any candidate will do
    LlmJudge judge(model);
    std::vector<Move> got;
    judge.judge_async(start, "idea", candidates, [&](std::vector<Move> m) { got = std::move(m); });
    EXPECT_EQ(got, candidates);
}

TEST(Commentary, GivesTheModelTheFacts) {
    CommentaryFacts f;
    f.side = "White";
    f.words = "hunt their queen";
    f.plan = "1. Capture their queen on d8.";
    f.status = "step 1 of 1";
    f.eval_before = 20;
    f.moves = {{"e5", 25}, {"Nf3", 30}, {"Qh4", -150}};
    f.first_move = 1;
    f.first_by_black = true;
    f.best_now = "Nf3";
    f.plan_now = "Qxf7+";
    f.cost_now = 0.4;
    const ChatRequest r = commentary_request(f);
    const std::string& text = r.messages.at(0).content;
    EXPECT_NE(text.find("hunt their queen"), std::string::npos);
    EXPECT_NE(text.find("1... e5  (evaluation after it: +0.2)"), std::string::npos);  // numbered as on a score sheet
    EXPECT_NE(text.find("2. Nf3"), std::string::npos);
    EXPECT_NE(text.find("2... Qh4  (evaluation after it: -1.5)"), std::string::npos);
    EXPECT_NE(text.find("costs about 20%"), std::string::npos);
    EXPECT_NE(text.find("still going: nobody is checkmated"), std::string::npos);
    EXPECT_TRUE(r.json_schema.empty());
}

// "losing (getting mated)" came back as "Black is now in checkmate": a mate
// score says how far off it is, and that it hasn't happened.
TEST(Commentary, AMateScoreSaysItHasNotHappened) {
    CommentaryFacts f;
    f.side = "Black";
    f.moves = {{"Bg5", -to_centipawns(Score::mate(3))}, {"Rc6", 10'000 - 30}};
    const std::string text = commentary_request(f).messages.at(0).content;
    EXPECT_NE(text.find("the opponent can force mate in 3 (not played yet)"), std::string::npos) << text;
    EXPECT_NE(text.find("can force mate in 3 (not played yet)"), std::string::npos);
    EXPECT_EQ(text.find("checkmated)"), std::string::npos);
}
