/**
 * @file judge.hpp
 * @brief The move judge: picks which allowed moves fit a strategy's Fuzzy goal.
 *
 * For an idea such as "play like a caveman" the language model picks the
 * candidate moves that fit, and Stockfish then plays the best of those. It is
 * slow and can misread the board, so the planner uses it only when no
 * building block can express the idea.
 */
#pragma once

#include "app/game_controller.hpp"
#include "llm/language_model.hpp"

namespace chess::llm {

/** @brief An IMoveJudge that asks a language model. */
class LlmJudge : public IMoveJudge {
public:
    /**
     * @brief Creates a judge that asks `model`.
     * @param model The model to ask; must outlive the judge.
     */
    explicit LlmJudge(ILanguageModel& model) : model_(model) {}
    /**
     * @brief Asks the model which candidates fit the idea.
     * @param pos The position to move in.
     * @param idea The Fuzzy rule's idea, in words.
     * @param candidates The moves the strategy allows; the answer is a subset.
     * @param done Called once, on the model's callback thread, with the moves
     *        the model picked, or with all candidates if it gave no usable
     *        answer (the strategy then only keeps its constraints).
     */
    void judge_async(const Position& pos, const std::string& idea, const std::vector<Move>& candidates,
                     std::function<void(std::vector<Move>)> done) override;

private:
    ILanguageModel& model_;
};

/**
 * @brief Reads the moves named in a judge's answer.
 * @param pos The position the SAN is read on.
 * @param answer The model's JSON, as in {"moves": ["e4", "Nf3"]}.
 * @param candidates The allowed moves; anything else is ignored.
 * @return The named moves that are among `candidates`, without duplicates,
 *         in the answer's order. Empty if the answer isn't JSON.
 * @note Exposed for tests.
 */
std::vector<Move> read_judgement(const Position& pos, std::string_view answer, const std::vector<Move>& candidates);

}  // namespace chess::llm
