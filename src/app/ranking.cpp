#include "app/ranking.hpp"

#include <algorithm>
#include <functional>

#include "core/notation.hpp"

namespace chess {

std::vector<RankedMove> rank_moves(const Position& pos, const SearchResult& result) {
    std::vector<RankedMove> scored;
    std::vector<Move> unscored = pos.legal_moves();
    // BEGIN SOLUTION(track7): Take each line's first move (skip illegal and duplicate ones), sort by score, grade each against the best.
    for (const auto& line : result.lines) {
        if (line.pv.empty()) continue;
        const auto m = parse_uci(pos, line.pv.front());
        if (!m || std::erase(unscored, *m) == 0) continue;  // illegal, or already listed
        scored.push_back({*m, line.score, Grade::Good});
    }
    std::ranges::stable_sort(scored, std::greater{}, [](const RankedMove& r) { return to_centipawns(*r.score); });
    const int best = scored.empty() ? 0 : to_centipawns(*scored.front().score);
    for (auto& r : scored) {
        const int cp = to_centipawns(*r.score);
        r.grade = classify(win_chance(best) - win_chance(cp), cp == best);
    }
    // END SOLUTION
    for (const Move& m : unscored) scored.push_back({m, std::nullopt, Grade::Good});
    return scored;
}

}  // namespace chess
