#include "daemon/plugin_engine.hpp"

#include <algorithm>
#include <utility>
#include <vector>

#include "core/notation.hpp"
#include "core/position.hpp"

namespace chess::daemon {

int PluginEngine::evaluate(const PluginHost& plugins, const std::string& fen) {
    int total = 0;
    for (const auto& p : plugins.plugins()) total += p.evaluate(fen).value_or(0);
    return total;
}

void PluginEngine::search_async(SearchRequest request, SearchCallback done) {
    const auto pos = Position::from_fen(request.fen);
    if (!pos) return done(std::unexpected("invalid position: " + pos.error()));
    const auto moves = pos->legal_moves();
    SearchResult result;
    if (moves.empty()) {
        result.lines.push_back({.depth = 0, .multipv = 1, .score = pos->in_check() ? Score::mate(0) : Score::cp(0), .pv = {}});
        return done(std::move(result));
    }
    const int sign = pos->side_to_move() == Color::White ? 1 : -1;
    std::vector<std::pair<int, std::string>> scored;
    for (const auto& m : moves) {
        const Position next = pos->after(m);
        int score = sign * evaluate(plugins_, next.fen());
        if (next.legal_moves().empty() && next.in_check()) score = 100'000;  // mate in one beats everything
        scored.emplace_back(score, to_uci(m));
    }
    std::ranges::stable_sort(scored, std::greater{}, &std::pair<int, std::string>::first);
    result.bestmove = scored.front().second;
    const auto n = std::min<std::size_t>(static_cast<std::size_t>(std::max(1, request.multipv)), scored.size());
    for (std::size_t i = 0; i < n; ++i) {
        const auto& [score, move] = scored[i];
        result.lines.push_back({.depth = 1,
                                .multipv = static_cast<int>(i) + 1,
                                .score = score == 100'000 ? Score::mate(1) : Score::cp(score),
                                .pv = {move}});
    }
    done(std::move(result));
}

}  // namespace chess::daemon
