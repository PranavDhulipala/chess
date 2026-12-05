#pragma once
// A stand-in engine for tests: answers instantly, on the caller's thread,
// with a predictable move. Lets you test code that uses an IEngine without
// starting Stockfish (fast, deterministic, works on any machine).

#include <algorithm>
#include <atomic>

#include "core/notation.hpp"
#include "core/position.hpp"
#include "engine/engine.hpp"

namespace chess {

class FakeEngine final : public IEngine {
public:
    // The fake always plays the first legal move and reports this score.
    explicit FakeEngine(Score score = Score::cp(0)) : score_(score) {}

    void search_async(SearchRequest request, SearchCallback done) override {
        ++searches_;
        auto pos = Position::from_fen(request.fen, request.variant);
        if (!pos) return done(std::unexpected("invalid position: " + pos.error()));
        SearchResult r;
        const auto moves = pos->legal_moves();
        if (!moves.empty()) r.bestmove = to_uci(moves.front());
        const int n = std::min<int>(std::max(1, request.multipv), static_cast<int>(moves.size()));
        for (int i = 0; i < n; ++i) {
            r.lines.push_back({.depth = 1, .multipv = i + 1, .score = Score::cp(score_.value - i), .pv = {to_uci(moves[static_cast<std::size_t>(i)])}});
        }
        if (moves.empty()) r.lines.push_back({.depth = 0, .multipv = 1, .score = pos->in_check() ? Score::mate(0) : Score::cp(0), .pv = {}});
        else r.lines.front().score = score_;
        done(std::move(r));
    }
    void stop() override {}
    void cancel_pending() override {}
    bool supports(Variant) const override { return true; }

    int searches() const { return searches_; }

private:
    Score score_;
    std::atomic<int> searches_{0};
};

}  // namespace chess
