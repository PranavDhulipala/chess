/**
 * @file planner.hpp
 * @brief The planner: a strategy in words becomes building blocks (app/strategy.hpp).
 *
 *   1. The model gets the board (board_text), the blocks it may use, and the
 *      person's words, and answers in JSON (strategy_json).
 *   2. Reality check: the app reads the answer and checks it on the actual
 *      board (validate, and "which moves would this allow right now?"). If
 *      something is wrong, the model is told exactly what, and tries again
 *      (up to `max_attempts`). The board is the judge, not another model.
 *   3. Stockfish says what following it costs right now (best move overall
 *      against the best move the strategy allows).
 *
 * Every callback runs on the executor's thread (the app's UI thread).
 */
#pragma once

#include <chrono>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/executor.hpp"
#include "app/strategy.hpp"
#include "engine/engine.hpp"
#include "llm/language_model.hpp"

namespace chess::llm {

/** @brief A strategy the planner found, with what it does and costs now. */
struct PlanProposal {
    Strategy strategy;            // ply 0: give it to GameController::set_strategy
    std::string understood;       // the idea as the model understood it
    std::string plain;            // describe(strategy): what it will actually do
    int attempts = 1;             // model answers it took
    int dropped = 0;              // rules the board couldn't play, left out of the last answer
    StrategyMode mode_now = StrategyMode::Free;  // what it allows here, if it's that side's turn
    std::size_t moves_now = 0;    // how many moves follow it here (0: any)
    // From Stockfish, if it was asked and it's that side's turn:
    std::optional<double> cost;   // win chance lost by following it now (0 .. 2)
    std::string plan_move;        // the best move that follows it (SAN)
    std::string best_move;        // the best move overall (SAN)
};

/** @brief A proposal, or why there's no plan (shown to the person as is). */
using PlanOutcome = std::expected<PlanProposal, std::string>;

/**
 * @brief The system prompt the model gets: the building blocks, with examples.
 * @return A reference to a static string.
 */
const std::string& planner_instructions();

/**
 * @brief Turns a strategy in words into a checked, costed Strategy.
 * @note Not thread-safe: call it, and destroy it, on the executor's thread.
 */
class Planner {
public:
    /**
     * @brief Creates a planner.
     * @param model The model to ask; must outlive the planner.
     * @param engine The engine that measures the cost; may be null (then
     *        there's no cost). Must outlive the planner if given.
     * @param executor Where every callback runs; must outlive the planner.
     */
    Planner(ILanguageModel& model, IEngine* engine, Executor& executor);
    /** @brief Destroys the planner; answers that arrive later are dropped. */
    ~Planner();
    Planner(const Planner&) = delete;
    Planner& operator=(const Planner&) = delete;

    /**
     * @brief Turns `words` into a strategy for `side` in `pos`.
     *
     * Replaces a plan in progress: its answer is dropped and its `done` never runs.
     * @param pos The position the strategy starts in.
     * @param side The side the strategy is for.
     * @param words The person's strategy text.
     * @param done Called once, on the executor, unless the plan is cancelled
     *        or replaced first.
     */
    void plan(const Position& pos, Color side, std::string words, std::function<void(PlanOutcome)> done);
    /** @brief Drops the plan in progress; its `done` never runs. */
    void cancel();
    /** @brief Whether a plan is in progress. */
    bool busy() const { return job_ != nullptr; }

    int max_attempts = 3;                       // model answers before giving up (or salvaging the last)
    std::chrono::milliseconds engine_time{600};  // per search; the cost takes two

private:
    struct Job;
    /**
     * @brief Wraps a model or engine callback so it is safe to call from any thread.
     * @param job The job the reply belongs to.
     * @param handler Runs later on the executor, and only while this planner
     *        exists and `job` is still the current one.
     * @return The callback to hand to the model or engine.
     */
    template <typename Reply>
    std::function<void(Reply)> when_current(std::shared_ptr<Job> job, std::function<void(Reply)> handler);
    /** @brief Sends the job's conversation to the model (one attempt). */
    void ask(std::shared_ptr<Job> job);
    /** @brief Checks an answer on the board; accepts it, retries, or gives up. */
    void on_answer(const std::shared_ptr<Job>& job, const ChatResult& answer);
    /** @brief Asks the engine what the proposal costs now, then finishes. */
    void measure(std::shared_ptr<Job> job, PlanProposal proposal);
    /** @brief Reports `outcome` if `job` is still current, and clears it. */
    void finish(const std::shared_ptr<Job>& job, PlanOutcome outcome);

    ILanguageModel& model_;
    IEngine* engine_;
    Executor& executor_;
    std::shared_ptr<Job> job_;  // the plan in progress, or null
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);  // callbacks after ~Planner do nothing
};

}  // namespace chess::llm
