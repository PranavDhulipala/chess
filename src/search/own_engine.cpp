#include "search/own_engine.hpp"

#include <exception>

#include "core/notation.hpp"
#include "core/position.hpp"

namespace chess {

OwnEngine::OwnEngine(search::Options options, std::unique_ptr<search::Evaluator> evaluator)
    : search_(options, std::move(evaluator)), worker_([this] { worker_loop(); }) {}

OwnEngine::~OwnEngine() {
    requests_.close();
    cancel_pending();
    // worker_ (a jthread) joins here, before the queue and the search go.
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
    auto pos = Position::from_fen(request.fen, request.variant);
    if (!pos) return std::unexpected("invalid position: " + pos.error());

    search::Limits limits;
    limits.movetime = request.movetime;
    limits.depth = search::depth_for_strength(request.strength.skill_level, request.strength.elo.value_or(0));
    const search::Result r = search_.go(*pos, {}, limits, {}, std::move(cancel));

    SearchResult result;
    InfoLine line;
    line.depth = r.depth;
    line.score = search::is_mate(r.score) ? Score::mate(search::mate_moves(r.score)) : Score::cp(r.score);
    if (r.best.from != NoSquare) {
        result.bestmove = to_uci(r.best);
        for (const Move& m : r.pv) line.pv.push_back(to_uci(m));
    }
    result.lines.push_back(std::move(line));
    return result;
}

}  // namespace chess
