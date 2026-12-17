/**
 * @file strategy_json.hpp
 * @brief Strategies as JSON: the shape the language model answers in, and
 *        reading its answer back into building blocks (app/strategy.hpp).
 *
 *   {"understood": "...", "impossible": "", "summary": "...",
 *    "always": [rule...],
 *    "steps": [{"label": "...", "moves": 0, "rules": [rule...]}]}
 *   rule: {"kind": "reach|capture|approach|castle|fuzzy|keep|only",
 *          "piece": "a1", "square": "a3", "types": ["rook"],
 *          "radius": 1, "count": 2, "castle": "either", "idea": ""}
 */
#pragma once

#include <expected>
#include <string>
#include <string_view>

#include "app/strategy.hpp"

namespace chess::llm {

/**
 * @brief The JSON Schema of an answer, for the model's structured output.
 * @return A reference to a static string.
 */
const std::string& strategy_schema();

/** @brief A model's answer, read into a strategy. */
struct ParsedStrategy {
    Strategy strategy;
    std::string understood;   // the idea, restated by the model
    std::string impossible;   // why it can't be done at all ("" if it can)
};

/**
 * @brief Reads a model's answer.
 * @param json The answer text.
 * @param side The side the strategy is for.
 * @return The parsed strategy, or an error about the JSON's shape
 *         ("step 2 rule 1: unknown kind 'attack'"). Whether the plan fits the
 *         board is validate()'s job, not this function's.
 */
std::expected<ParsedStrategy, std::string> parse_strategy(std::string_view json, Color side);

}  // namespace chess::llm
