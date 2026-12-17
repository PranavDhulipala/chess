/**
 * @file game_review.cpp
 * @brief Grading one move from two analyses, move accuracy, and a game's summary.
 */
#include "app/game_review.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

#include "core/notation.hpp"

namespace chess {

std::optional<MoveReview> review_move(const Position& before, const Move& move, const SearchResult& pre, const SearchResult& post) {
    const auto pre_score = pre.score();
    const auto post_score = post.score();
    if (!pre_score || !post_score || pre.bestmove.empty()) return std::nullopt;
    const std::string uci = to_uci(move);
    MoveReview r;
    r.feedback = assess_move(*pre_score, *post_score, uci == pre.bestmove);
    // The score after the move is from the opponent's view: flip it.
    r.win_lost = std::max(0.0, win_chance(to_centipawns(*pre_score)) - win_chance(-to_centipawns(*post_score)));
    if (!post.lines.empty()) r.what_next = post.lines.front().pv;

    // Brilliant (a sacrifice that works) and Great (the only good move).
    std::vector<std::string> line{uci};  // the move, then the engine's expected replies
    line.insert(line.end(), r.what_next.begin(), r.what_next.end());
    const std::optional<double> gap = pre.lines.size() >= 2
                                          ? std::optional(win_chance(to_centipawns(*pre_score)) - win_chance(to_centipawns(pre.lines[1].score)))
                                          : std::nullopt;
    const Grade special = special_grade(r.feedback.grade, is_sacrifice(before, line), win_chance(to_centipawns(*pre_score)), gap);
    if (special == Grade::Brilliant) r.feedback.note = "A sacrifice that works: it gives up material, and the engine agrees.";
    if (special == Grade::Great) r.feedback.note = "The only good move here: everything else was much worse.";
    r.feedback.grade = special;

    r.best_uci = pre.bestmove;
    const auto best = parse_uci(before, pre.bestmove);
    r.best_san = best ? to_san(before, *best) : pre.bestmove;
    return r;
}

double move_accuracy(double win_lost) {
    // lichess works in win percent (0 .. 100); a win chance (-1 .. 1) is half as fine.
    const double percent_lost = 50.0 * win_lost;
    return std::clamp(103.1668 * std::exp(-0.04354 * percent_lost) - 3.1669, 0.0, 100.0);
}

ReviewSummary summarize(std::span<const std::optional<MoveReview>> plies, Color first_mover) {
    ReviewSummary s;
    std::array<std::vector<double>, 2> accuracies;
    for (std::size_t i = 0; i < plies.size(); ++i) {
        if (!plies[i]) continue;
        const auto side = static_cast<std::size_t>(i % 2 == 0 ? first_mover : ~first_mover);
        const Grade g = plies[i]->feedback.grade;
        ++s.counts[side][static_cast<std::size_t>(g)];
        accuracies[side].push_back(move_accuracy(plies[i]->win_lost));
        if (g == Grade::Brilliant || g == Grade::Great || g == Grade::Mistake || g == Grade::Blunder) s.key_moments.push_back(i);
    }
    for (std::size_t side = 0; side < 2; ++side)
        if (const auto& a = accuracies[side]; !a.empty())
            s.accuracy[side] = std::accumulate(a.begin(), a.end(), 0.0) / static_cast<double>(a.size());
    return s;
}

}  // namespace chess
