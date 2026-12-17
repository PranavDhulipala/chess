/**
 * @file commentary.cpp
 * @brief Builds the commentator's prompt from facts the app and Stockfish know.
 */
#include "llm/commentary.hpp"

#include <cmath>
#include <format>

namespace chess::llm {

namespace {

// An evaluation in pawns, as people say it: "+0.3". A mate score keeps its
// distance and says it hasn't happened: "losing (getting mated)" came back as
// "Black is now in checkmate".
std::string pawns(std::optional<int> cp) {
    if (!cp) return "?";
    if (std::abs(*cp) < 9000) return std::format("{:+.1f}", *cp / 100.0);
    const int moves = (10'000 - std::abs(*cp)) / 10;  // as app/coach.hpp's to_centipawns() packs it
    if (moves == 0) return *cp > 0 ? "the opponent is checkmated" : "checkmated";
    return *cp > 0 ? std::format("can force mate in {} (not played yet)", moves)
                   : std::format("the opponent can force mate in {} (not played yet)", moves);
}

// The moves numbered as on a score sheet ("12. Nf3", "12... e5"), each with
// the evaluation after it. A long game keeps only its last moves.
std::string score_sheet(const CommentaryFacts& f) {
    constexpr std::size_t MaxMoves = 40;
    std::string out;
    const std::size_t skip = f.moves.size() > MaxMoves ? f.moves.size() - MaxMoves : 0;
    if (skip > 0) out += std::format("  ({} earlier moves left out)\n", skip);
    for (std::size_t i = skip; i < f.moves.size(); ++i) {
        const std::size_t ply = i + (f.first_by_black ? 1 : 0);  // half-moves counted from White's move `first_move`
        const int number = f.first_move + static_cast<int>(ply / 2);
        const bool white_moved = ply % 2 == 0;
        out += std::format("  {}{} {}  (evaluation after it: {})\n", number, white_moved ? "." : "...", f.moves[i].san,
                           pawns(f.moves[i].eval));
    }
    return out.empty() ? "  (none yet)\n" : out;
}

// Stockfish's move now against the plan's, and what the difference costs.
std::string the_choice_now(const CommentaryFacts& f) {
    if (f.best_now.empty()) return "";
    std::string out = std::format("Now Stockfish's best move is {}.", f.best_now);
    if (f.plan_now.empty()) return out;
    if (f.plan_now == f.best_now) return out + " That move also follows the plan.";
    // Win chance runs from -1 to +1, so a cost of 2 is 100%.
    const int percent = f.cost_now ? static_cast<int>(std::lround(*f.cost_now * 50)) : 0;
    return out + std::format(" Following the plan means {} instead, which costs about {}% of the winning chances.", f.plan_now, percent);
}

}  // namespace

ChatRequest commentary_request(const CommentaryFacts& f) {
    // Only facts the app knows for sure: a small model asked to analyse on
    // its own invents variations.
    const std::string prompt = std::format(
        "A chess player is trying out a strategy for {} to see where it leads.\n"
        "Their words: \"{}\"\nWhat the program makes {} do:\n{}\n"
        "Where it stands (• not reached yet, ✓ reached, ✗ failed): {}\n\n"
        "Evaluations are Stockfish's, in pawns from {}'s point of view (+1.0 = a pawn up).\n"
        "Evaluation when the strategy started: {}\nMoves since then (both sides):\n{}\n{}\nThe game: {}\n\n{}\n"
        "In 3 to 5 short sentences, tell the player how the strategy is going: what it has gained or cost so far, "
        "the moment it went wrong (if it did) and why, and what to watch for now. Use only the facts above: "
        "don't invent variations, and don't call anything checkmate, lost or won unless the facts say so. "
        "Talk to them directly, plainly, no lists.",
        f.side, f.words, f.side, f.plan, f.status, f.side, pawns(f.eval_before), score_sheet(f), the_choice_now(f),
        f.result.empty() ? "still going: nobody is checkmated" : f.result, f.board);
    return {{{"user", prompt}}, "", 0.2};
}

}  // namespace chess::llm
