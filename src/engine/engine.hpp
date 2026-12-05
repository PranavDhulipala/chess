#pragma once
// The engine interface the rest of the program uses. The app never talks to
// Stockfish directly: it talks to an IEngine. Tests use FakeEngine, the app
// uses UciEngine, and later your own engine (track 9) plugs in the same way.

#include <chrono>
#include <expected>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/variant.hpp"
#include "engine/uci.hpp"

namespace chess {

// How strong the engine should play.
struct Strength {
    int skill_level = 20;     // Stockfish "Skill Level", 0..20
    std::optional<int> elo;   // if set, UCI_LimitStrength with this UCI_Elo

    static Strength full() { return {}; }
    static Strength skill(int level) { return {level, std::nullopt}; }
    static Strength rating(int elo) { return {20, elo}; }
};

struct SearchRequest {
    std::string fen;
    std::chrono::milliseconds movetime{500};
    int multipv = 1;          // how many best lines to report
    Strength strength = Strength::full();
    Variant variant = Variant::Standard;  // track 13: the rules `fen` follows (see supports())
};

struct SearchResult {
    std::string bestmove;          // UCI notation; empty if there are no legal moves
    std::vector<InfoLine> lines;   // lines[0] is multipv 1 (the best line), and so on

    // The score of the best line, from the side to move's view.
    std::optional<Score> score() const {
        if (lines.empty()) return std::nullopt;
        return lines.front().score;
    }
};

using SearchOutcome = std::expected<SearchResult, std::string>;
using SearchCallback = std::function<void(SearchOutcome)>;

class IEngine {
public:
    virtual ~IEngine() = default;

    // Queues a search; `done` is called exactly once, *on an engine thread*,
    // with the result or an error (including "cancelled").
    virtual void search_async(SearchRequest request, SearchCallback done) = 0;

    // Makes the running search finish early (it still reports its best move).
    virtual void stop() = 0;

    // Drops every queued search (their callbacks get "cancelled") and stops
    // the running one.
    virtual void cancel_pending() = 0;

    // Track 13: whether this engine can search positions of variant `v`. A
    // search for an unsupported variant fails with an error. Most engines
    // know standard chess only; Stockfish adds Chess960 (UCI_Chess960); our
    // own engine plays every Variant.
    virtual bool supports(Variant v) const { return v == Variant::Standard; }

    // Convenience: the same search as a std::future. Built on search_async,
    // so each engine implements only one way of searching.
    std::future<SearchResult> search(SearchRequest request) {
        auto promise = std::make_shared<std::promise<SearchResult>>();
        auto future = promise->get_future();
        search_async(std::move(request), [promise](SearchOutcome outcome) {
            if (outcome) promise->set_value(std::move(*outcome));
            else promise->set_exception(std::make_exception_ptr(std::runtime_error(outcome.error())));
        });
        return future;
    }
};

}  // namespace chess
