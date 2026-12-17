/**
 * @file planner.cpp
 * @brief The planner's loop: ask the model, check the answer on the board, retry or
 *        salvage, then measure the cost with Stockfish.
 */
#include "llm/planner.hpp"

#include <algorithm>
#include <format>
#include <cctype>
#include <span>

#include "app/coach.hpp"
#include "core/notation.hpp"
#include "llm/board_text.hpp"
#include "llm/strategy_json.hpp"

namespace chess::llm {

const std::string& planner_instructions() {
    static const std::string text = R"(You turn a chess player's strategy, in their own words, into rules a chess program can follow exactly.
The program then plays the best moves that follow your rules, even moves a strong engine would never choose. You do NOT choose moves yourself: you only translate the idea into rules.

Answer with JSON only:
- "understood": the idea in one short sentence, in your words.
- "impossible": "" normally. If the idea can't be played with moves on this board, say WHY here in one plain sentence (not the player's words back) and leave "steps" empty. Resigning, offering a draw, taking moves back or changing the rules are not moves: "resign first" -> "impossible": "Resigning isn't a move: press Resign to end the game.", "steps": [].
- "summary": one or two plain sentences saying what the plan will make the side do.
- "always": rules that hold for the whole plan. Only "keep" and "only" rules may go here, and ONLY when the player's words forbid moving some pieces ("never move my queen", "only pawns"). Most plans have none: "always": [].
- "steps": the plan, in order. Each step: "label" (2 to 5 words), "moves" (how many of our moves the step lasts at most; 0 = until its goals are done), "rules".

Keep it small: usually one or two rules per step, and only what the player asked for. But cover ALL of it: "the rooks", "my knights", "both bishops" mean every one of them, so one rule per piece. Don't add rules they didn't ask for: the program already plays the best moves that fit.
A step is over when all its goal rules are done (or failed), or after its "moves". A step with no goal rules MUST have "moves" > 0.

Rules. Squares are like "e4". "piece" is the square where a piece stands NOW on the board below.
Goal rules (things to make progress on):
- {"kind":"reach","piece":"a1","square":"a3"}: get OUR piece standing on a1 to a3.
- {"kind":"capture","piece":"d8","types":["knight","bishop"]}: capture THEIR piece on d8, hunting it with our pieces of those types (leave types empty: any of our pieces). Never the king.
- {"kind":"approach","piece":"e8","types":["queen","rook"],"radius":1,"count":2}: bring "count" of our pieces of those types within "radius" squares of THEIR piece on e8 (their king: "attack the king"). Instead of "piece" you may give a "square" to go near. Leave types empty for knights, bishops, rooks and queens.
- {"kind":"castle","castle":"king"}: castle ("king" side, "queen" side, or "either").
- {"kind":"fuzzy","idea":"..."}: ONLY when no other rule can express the idea (a style or a feeling). A slower judge then picks the fitting moves one at a time.
Constraint rules (things that are not allowed):
- {"kind":"keep","piece":"d1"}: OUR piece on d1 never moves.
- {"kind":"only","types":["pawn","rook"]}: only our pieces of those types may move.

Examples (White, starting position):
"get my rooks out first" -> "always":[], "steps":[{"label":"Rooks out","moves":0,"rules":[{"kind":"reach","piece":"a1","square":"a3"},{"kind":"reach","piece":"h1","square":"h3"}]}]
  (plural: EVERY rook gets a rule. The program moves the a- and h-pawns first by itself: making room counts as progress)
"get my queen's rook out" -> "always":[], "steps":[{"label":"Rook out","moves":0,"rules":[{"kind":"reach","piece":"a1","square":"a3"}]}]
"hunt their queen" -> "always":[], "steps":[{"label":"Hunt the queen","moves":0,"rules":[{"kind":"capture","piece":"d8","types":[]}]}]
"use the rooks as my opening pieces" -> "always":[], "steps":[{"label":"Rooks first","moves":0,"rules":[{"kind":"only","types":["pawn","rook"]},{"kind":"reach","piece":"a1","square":"a3"},{"kind":"reach","piece":"h1","square":"h3"}]}]
  (here "only" belongs to the step: once the rooks are out, every piece may move again)
"castle and then throw the h-pawn at them" -> "always":[], "steps":[{"label":"Castle","moves":0,"rules":[{"kind":"castle","castle":"either"}]},{"label":"h-pawn storm","moves":0,"rules":[{"kind":"reach","piece":"h2","square":"h5"}]}]
"attack their king with everything" -> "always":[], "steps":[{"label":"King attack","moves":0,"rules":[{"kind":"approach","piece":"e8","types":[],"radius":2,"count":4}]}]
"never touch my queen, just attack the king" -> "always":[{"kind":"keep","piece":"d1"}], "steps":[{"label":"King attack","moves":0,"rules":[{"kind":"approach","piece":"e8","types":[],"radius":2,"count":3}]}]
"only pawn moves for 6 moves" -> "always":[], "steps":[{"label":"Pawns only","moves":6,"rules":[{"kind":"only","types":["pawn"]}]}]
"play only with my rooks and bishops" -> "always":[{"kind":"only","types":["rook","bishop","pawn"]}], "steps":[]
  (a restriction with no aim: just the "always" rule, which holds until the player clears the plan, and no steps. Don't invent goals the restriction blocks. Pawns are added because the rooks and bishops can't get out without pawn moves; leave them out if the words say "no pawns")
"trade off all the pieces" -> "always":[], "steps":[{"label":"Trade pieces","moves":15,"rules":[{"kind":"fuzzy","idea":"trade pieces: prefer captures and moves that offer an exchange of equal pieces"}]}]
"play like a caveman" -> "always":[], "steps":[{"label":"Caveman","moves":10,"rules":[{"kind":"fuzzy","idea":"crude, direct attacking moves that charge forward"}]}]
"try scholar's mate" -> "always":[], "steps":[{"label":"Aim at f7","moves":0,"rules":[{"kind":"reach","piece":"e2","square":"e4"},{"kind":"reach","piece":"f1","square":"c4"},{"kind":"reach","piece":"d1","square":"h5"}]},{"label":"Queen takes f7","moves":0,"rules":[{"kind":"capture","piece":"f7","types":["queen"]}]}]
  (a named opening, attack or trap: spell out its actual moves as reach and capture rules, from what you know of it)

Use the real squares of the board below: "piece" must hold one of OUR pieces for reach and keep, one of THEIR pieces for capture and approach.
Pawns only move forward and change file only by capturing. Bishops stay on their square colour.
Follow the player's idea even if it is bad: they want to see what happens. Do not make it "better".)";
    return text;
}

// One plan() call: everything its callbacks need, shared between them. A
// Job is current while job_ points at it; cancel() or a newer plan() makes
// it stale, and every late answer for it is then dropped.
struct Planner::Job {
    Position pos;
    Color side = Color::White;
    std::string words;
    std::function<void(PlanOutcome)> done;
    std::vector<ChatMessage> messages;  // the whole conversation so far, sent again with every attempt
    int attempts = 0;
};

namespace {

// The reality check: what's wrong with the model's strategy on the real
// board, as plain sentences the model can act on. Empty: it can be played.
// Also notes what it allows right now (proposal.mode_now, moves_now).
std::vector<std::string> board_problems(PlanProposal& proposal, const Position& pos) {
    const Strategy& s = proposal.strategy;
    std::vector<std::string> problems = validate(s, pos);
    if (!problems.empty()) return problems;
    const std::span<const Position> positions(&pos, 1);
    const StrategyState state = track_strategy(s, positions, {});
    if (state.finished(s) && s.always.empty())
        problems.emplace_back("every step is already done on this board: the plan would do nothing");
    if (pos.side_to_move() == s.side) {
        const StrategyMoves now = strategy_moves(s, state, pos);
        if (now.mode == StrategyMode::Broken)
            problems.emplace_back("the constraints leave no legal move right now: loosen the \"only\" or \"keep\" rules");
        if (now.mode == StrategyMode::Stuck)
            problems.emplace_back("no allowed move makes progress on the first step: an \"only\" or \"keep\" rule blocks "
                               "the pieces it needs (castling, for one, needs the pieces between king and rook to move)");
        proposal.mode_now = now.mode;
        proposal.moves_now = now.moves.size();
    }
    return problems;
}

// The last answer, minus what the board can't play: each rule that fails on
// its own is dropped, then each step left with nothing to do. nullopt when
// nothing was dropped or what's left still doesn't fit the board.
std::optional<PlanProposal> salvage(PlanProposal proposal, const Position& pos) {
    Strategy& s = proposal.strategy;
    const auto unplayable = [&](const Rule& r) {
        Strategy probe;
        probe.side = s.side;
        probe.steps.push_back(Step{.label = {}, .rules = {r}, .moves = 1});
        return !validate(probe, pos).empty();
    };
    std::size_t dropped = std::erase_if(s.always, unplayable);
    for (Step& step : s.steps) dropped += std::erase_if(step.rules, unplayable);
    std::erase_if(s.steps, [](const Step& step) {
        return step.moves == 0 && std::ranges::none_of(step.rules, [](const Rule& r) { return is_goal(r.kind); });
    });
    if (dropped == 0 || (s.steps.empty() && s.always.empty())) return std::nullopt;
    if (!board_problems(proposal, pos).empty()) return std::nullopt;
    proposal.dropped = static_cast<int>(dropped);
    return proposal;
}

// A last step that only forbids moves and never ends means "from now on":
// its rules become `always` rules ("don't use the bishops" often comes back
// as Keep rules in a step with no goal and no length).
void hold_open_ended_constraints(Strategy& s) {
    if (s.steps.empty()) return;
    const Step& last = s.steps.back();
    const bool constraints_only = std::ranges::none_of(last.rules, [](const Rule& r) { return is_goal(r.kind); });
    if (last.moves != 0 || !constraints_only) return;
    s.always.insert(s.always.end(), last.rules.begin(), last.rules.end());
    s.steps.pop_back();
}

// The message that sends the problems back to the model.
std::string feedback(const std::vector<std::string>& problems) {
    std::string text = "The program checked your answer against the board and found problems:\n";
    for (const auto& p : problems) text += "- " + p + "\n";
    return text + "Fix them and answer again with the whole JSON.";
}

// What the person sees when the model never got it right.
std::string giving_up(const std::vector<std::string>& problems) {
    std::string text = "I couldn't turn that into a plan that fits the board:";
    for (const auto& p : problems) text += "\n- " + p;
    return text;
}

// The win chance lost by playing the plan's best move instead of the best
// move (0 .. 2, as in the coach). nullopt if a search has no score.
std::optional<double> plan_cost(const SearchResult& best, const SearchResult& plan) {
    const auto best_score = best.score();
    const auto plan_score = plan.score();
    if (!best_score || !plan_score) return std::nullopt;
    // Never below 0: the plan's move can't be better than the best move,
    // but two separate searches can disagree a little.
    return std::max(0.0, win_chance(to_centipawns(*best_score)) - win_chance(to_centipawns(*plan_score)));
}

std::string san_of(const Position& pos, const std::string& uci) {
    const auto m = parse_uci(pos, uci);
    return m ? to_san(pos, *m) : "";
}

}  // namespace

Planner::Planner(ILanguageModel& model, IEngine* engine, Executor& executor) : model_(model), engine_(engine), executor_(executor) {}

Planner::~Planner() = default;

void Planner::plan(const Position& pos, Color side, std::string words, std::function<void(PlanOutcome)> done) {
    auto job = std::make_shared<Job>();
    job->pos = pos;
    job->side = side;
    job->words = std::move(words);
    job->done = std::move(done);
    job->messages = {
        {"system", planner_instructions()},
        {"user", std::format("{}\nThe player's strategy for {}: \"{}\"", board_text(pos, side), color_name(side), job->words)},
    };
    job_ = job;  // any older job is stale from now on
    ask(std::move(job));
}

void Planner::cancel() { job_.reset(); }

template <typename Reply>
std::function<void(Reply)> Planner::when_current(std::shared_ptr<Job> job, std::function<void(Reply)> handler) {
    std::weak_ptr<bool> alive = alive_;
    // The executor outlives the planner, so posting through it is safe even if
    // the planner is destroyed meanwhile; `this` is only touched on the
    // executor, after checking it's still alive.
    return [this, &executor = executor_, alive, job, handler](Reply reply) {
        if (alive.expired()) return;
        executor.post([this, alive, job, handler, reply = std::move(reply)] {
            if (alive.expired() || job_ != job) return;  // cancelled, or replaced by a newer plan
            handler(reply);
        });
    };
}

void Planner::ask(std::shared_ptr<Job> job) {
    ++job->attempts;
    ChatRequest request{job->messages, strategy_schema(), 0.2};
    model_.chat_async(std::move(request), when_current<ChatResult>(job, [this, job](ChatResult answer) { on_answer(job, answer); }));
}

void Planner::on_answer(const std::shared_ptr<Job>& job, const ChatResult& answer) {
    if (!answer) return finish(job, std::unexpected("the language model didn't answer: " + answer.error()));

    auto parsed = parse_strategy(*answer, job->side);
    // "Impossible" wins even when the model filled in steps anyway: those
    // steps are guesses at an idea it just said can't be played.
    if (parsed && !parsed->impossible.empty()) return finish(job, std::unexpected(parsed->impossible));

    PlanProposal proposal;
    std::vector<std::string> problems;
    if (!parsed) {
        problems.push_back(parsed.error());
    } else {
        proposal.strategy = parsed->strategy;
        hold_open_ended_constraints(proposal.strategy);
        proposal.strategy.text = job->words;
        proposal.strategy.ply = 0;
        proposal.understood = parsed->understood;
        problems = board_problems(proposal, job->pos);
    }

    if (problems.empty()) {
        proposal.attempts = job->attempts;
        proposal.plain = describe(proposal.strategy, job->pos);
        return measure(job, std::move(proposal));
    }
    if (job->attempts >= max_attempts) {
        if (parsed)
            if (auto kept = salvage(std::move(proposal), job->pos)) {
                kept->attempts = job->attempts;
                kept->plain = describe(kept->strategy, job->pos);
                return measure(job, std::move(*kept));
            }
        return finish(job, std::unexpected(giving_up(problems)));
    }
    job->messages.push_back({"assistant", *answer});
    job->messages.push_back({"user", feedback(problems)});
    ask(job);
}

void Planner::measure(std::shared_ptr<Job> job, PlanProposal proposal) {
    // Stockfish's view: only when it's that side's turn and the plan restricts the moves.
    if (!engine_ || job->pos.side_to_move() != job->side || proposal.moves_now == 0) return finish(job, std::move(proposal));

    // Two searches, one after the other (an engine runs one at a time): the
    // best move overall, then the best move among the plan's.
    const Position& pos = job->pos;
    const StrategyState state = track_strategy(proposal.strategy, std::span<const Position>(&pos, 1), {});
    const SearchRequest best_request{
        .fen = pos.fen(), .movetime = engine_time, .multipv = 1, .strength = Strength::full()};
    SearchRequest plan_request = best_request;
    plan_request.searchmoves = to_uci(strategy_moves(proposal.strategy, state, pos).moves);

    // Shared, so both callbacks fill in the same proposal.
    auto result = std::make_shared<PlanProposal>(std::move(proposal));
    engine_->search_async(best_request, when_current<SearchOutcome>(job, [this, job, result, plan_request](SearchOutcome best) {
        if (!best) return finish(job, std::move(*result));  // no engine: no cost, still a plan
        engine_->search_async(plan_request, when_current<SearchOutcome>(job, [this, job, result, best_result = *best](SearchOutcome plan) {
            if (plan) {
                result->plan_move = san_of(job->pos, plan->bestmove);
                result->best_move = san_of(job->pos, best_result.bestmove);
                result->cost = plan_cost(best_result, *plan);
            }
            finish(job, std::move(*result));
        }));
    }));
}

void Planner::finish(const std::shared_ptr<Job>& job, PlanOutcome outcome) {
    if (job_ != job) return;
    job_.reset();
    job->done(std::move(outcome));
}

}  // namespace chess::llm
