/**
 * @file own_engine.cpp
 * @brief OwnEngine: the worker thread that runs queued searches and converts
 *        their results to the app's SearchResult.
 */
#include "search/own_engine.hpp"

#include <exception>

#include "core/notation.hpp"
#include "core/position.hpp"

namespace chess {

namespace {

// A search score (score.hpp) as the app's engine Score: centipawns, or full moves to mate.
Score to_engine_score(int score) {
    return search::is_mate(score) ? Score::mate(search::mate_moves(score)) : Score::cp(score);
}

}  // namespace

OwnEngine::OwnEngine(search::Options options, std::unique_ptr<search::Evaluator> evaluator)
    : search_(options, std::move(evaluator)), worker_([this] { worker_loop(); }) {}

OwnEngine::~OwnEngine() {
    requests_.close();
    cancel_pending();
    worker_.join();  // now, not at the end of the destructor: before the queue and the search go
}

void OwnEngine::search_async(SearchRequest request, SearchCallback done) {
    if (!requests_.push(Pending{std::move(request), done})) done(std::unexpected("cancelled"));
}

void OwnEngine::stop() {
    std::lock_guard lock(stop_mutex_);
    current_.request_stop();
}

void OwnEngine::cancel_pending() {
    for (auto& p : requests_.drain()) p.done(std::unexpected("cancelled"));
    stop();
}

void OwnEngine::new_game() { search_.new_game(); }

void OwnEngine::worker_loop() {
    while (auto pending = requests_.pop()) {
        std::stop_token token;
        {
            std::lock_guard lock(stop_mutex_);
            current_ = std::stop_source{};
            token = current_.get_token();
        }
        SearchOutcome outcome = run(pending->request, token);
        try {
            pending->done(std::move(outcome));
        } catch (...) {
            // A throwing callback must not take the engine thread down.
        }
    }
}

SearchOutcome OwnEngine::run(const SearchRequest& request, std::stop_token cancel) {
    auto pos = Position::from_fen(request.fen);
    if (!pos) return std::unexpected("invalid position: " + pos.error());

    search::Limits limits;
    limits.movetime = request.movetime;
    limits.multipv = request.multipv;
    limits.depth = search::depth_for_strength(request.strength.skill_level, request.strength.elo.value_or(0));
    for (const std::string& uci : request.searchmoves)
        if (const auto m = parse_uci(*pos, uci)) limits.searchmoves.push_back(*m);
    const std::vector<std::uint64_t> history = history_keys(request);  // the game so far, for repetitions
    const search::Result r = search_.go(*pos, history, limits, std::move(cancel));

    SearchResult result;
    if (r.best.from == NoSquare) {  // no legal moves: one line with the mate or stalemate score, as UCI engines do
        result.lines.push_back(InfoLine{.depth = 0, .multipv = 1, .score = to_engine_score(r.score), .pv = {}});
        return result;
    }
    result.bestmove = to_uci(r.best);
    for (std::size_t k = 0; k < r.lines.size(); ++k) {
        InfoLine line{.depth = r.depth, .multipv = static_cast<int>(k) + 1, .score = to_engine_score(r.lines[k].score), .pv = {}};
        for (const Move& m : r.lines[k].pv) line.pv.push_back(to_uci(m));
        result.lines.push_back(std::move(line));
    }
    return result;
}

}  // namespace chess
