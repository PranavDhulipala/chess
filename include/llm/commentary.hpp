/**
 * @file commentary.hpp
 * @brief The commentator: how a strategy is going, in plain words.
 *
 * The model gets facts only the app and Stockfish can know (the moves, the
 * evaluation after each, what the plan costs now), so it explains rather
 * than guesses.
 */
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "llm/language_model.hpp"

namespace chess::llm {

/** @brief Everything the commentator is told about one side's strategy. */
struct CommentaryFacts {
    std::string side;                 // "White" or "Black": whose strategy
    std::string words;                // the strategy in the player's words
    std::string plan;                 // describe(strategy)
    std::string status;               // where it stands: "step 2 of 3", "done", "stuck"...
    /** @brief One half-move since the strategy was set. */
    struct Ply {
        std::string san;              // the move
        std::optional<int> eval;      // Stockfish after it, in centipawns, from `side`'s view
    };
    std::optional<int> eval_before;   // when the strategy was set, from `side`'s view
    std::vector<Ply> moves;           // since the strategy was set
    int first_move = 1;               // the move number of moves[0], as in "12." or "12..."
    bool first_by_black = false;      // moves[0] is Black's
    std::string board;                // board_text of the position now
    std::string best_now;             // Stockfish's move now (SAN), if it's `side`'s turn
    std::string plan_now;             // the best move that follows the plan now
    std::optional<double> cost_now;   // win chance it costs now (0 .. 2)
    std::string result;               // how the game ended ("White wins by checkmate"); "" while it goes on
};

/**
 * @brief Builds the chat that asks for a comment.
 * @param facts What happened since the strategy was set.
 * @return A free-text request; the answer is a few sentences.
 */
ChatRequest commentary_request(const CommentaryFacts& facts);

}  // namespace chess::llm
