/**
 * @file ranking.cpp
 * @brief rank_moves(): every legal move, scored and graded from a MultiPV search.
 */
#include "app/ranking.hpp"

#include <algorithm>
#include <functional>

#include "core/notation.hpp"

namespace chess {

std::vector<RankedMove> rank_moves(const Position& pos, const SearchResult& result) {
    std::vector<RankedMove> scored;
    std::vector<Move> unscored = pos.legal_moves();
    for (const auto& line : result.lines) {
        if (line.pv.empty()) continue;
        const auto m = parse_uci(pos, line.pv.front());
        if (!m || std::erase(unscored, *m) == 0) continue;  // illegal, or already listed
        scored.push_back({*m, line.score, Grade::Good});
    }
    std::ranges::stable_sort(scored, std::greater{}, [](const RankedMove& r) { return to_centipawns(*r.score); });
    const int best = scored.empty() ? 0 : to_centipawns(*scored.front().score);
    // The gap to the second-best move makes the best one Great (the only good move).
    const std::optional<double> gap = scored.size() >= 2 ? std::optional(win_chance(best) - win_chance(to_centipawns(*scored[1].score)))
                                                         : std::nullopt;
    for (std::size_t i = 0; i < scored.size(); ++i) {
        RankedMove& r = scored[i];
        const int cp = to_centipawns(*r.score);
        const Grade base = classify(win_chance(best) - win_chance(cp), i == 0);
        const auto line = std::ranges::find_if(result.lines, [&](const InfoLine& l) { return !l.pv.empty() && l.pv.front() == to_uci(r.move); });
        const bool sacrifice = line != result.lines.end() && is_sacrifice(pos, line->pv);
        r.grade = special_grade(base, sacrifice, win_chance(best), i == 0 ? gap : std::nullopt);
    }
    for (const Move& m : unscored) scored.push_back({m, std::nullopt, Grade::Good});
    return scored;
}

}  // namespace chess
