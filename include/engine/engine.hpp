/**
 * @file engine.hpp
 * @brief The engine interface the rest of the program uses, and the search
 *        request and result types it works with.
 *
 * The app never talks to Stockfish directly: it talks to an IEngine. Tests use
 * FakeEngine, the app uses UciEngine, and the in-house engine (OwnEngine)
 * plugs in the same way.
 */
#pragma once

#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "engine/uci.hpp"

namespace chess {

/** @brief How strong the engine should play. */
struct Strength {
    int skill_level = 20;     // Stockfish "Skill Level", 0..20
    std::optional<int> elo;   // if set, UCI_LimitStrength with this UCI_Elo; overrides skill_level

    /** @brief Full strength: skill level 20, no Elo limit. */
    static Strength full() { return {}; }

    /**
     * @brief A Stockfish skill level, without an Elo limit.
     * @param level Skill level, 0 (weakest) to 20 (full strength).
     * @return The strength.
     */
    static Strength skill(int level) { return {level, std::nullopt}; }

    /**
     * @brief An Elo-limited strength (UCI_LimitStrength + UCI_Elo).
     * @param elo The target rating, within the range the engine supports.
     * @return The strength.
     */
    static Strength rating(int elo) { return {20, elo}; }
};

/** @brief One search to run: the position, the time to spend and how. */
struct SearchRequest {
    std::string fen;                          // the position to search
    std::chrono::milliseconds movetime{500};  // time to think, sent as "go movetime"
    int multipv = 1;                          // how many best lines to report
    Strength strength = Strength::full();
    // Consider only these moves (UCI notation) at the root, however bad the
    // engine thinks they are: UCI "go searchmoves". Empty: every legal move.
    std::vector<std::string> searchmoves{};
    // The game so far, so the engine can see repetitions: playing `moves` (UCI)
    // from `start_fen` reaches `fen`. Empty: the engine sees only `fen`.
    std::string start_fen{};
    std::vector<std::string> moves{};
};

/**
 * @brief The keys (Position::hash) of the positions before the request's
 *        position, oldest first, taken from its history.
 * @param request The request; only `fen`, `start_fen` and `moves` are used.
 * @return One key per move in `moves`. Empty if the request has no history, or
 *         if its moves are illegal or don't reach `fen`; the engine is then told
 *         only `fen`, never a different position.
 */
std::vector<std::uint64_t> history_keys(const SearchRequest& request);

/**
 * @brief The UCI "position" command for a request.
 * @param request The request.
 * @return "position fen <start_fen> moves ..." when the history is good (see
 *         history_keys), else "position fen <fen>".
 */
std::string uci_position(const SearchRequest& request);

/** @brief What a search found. */
struct SearchResult {
    std::string bestmove;          // UCI notation; empty if there are no legal moves
    std::vector<InfoLine> lines;   // lines[0] is multipv 1 (the best line), and so on

    /**
     * @brief The score of the best line, from the side to move's view.
     * @return The score, or nullopt if the engine reported no lines.
     */
    std::optional<Score> score() const {
        if (lines.empty()) return std::nullopt;
        return lines.front().score;
    }
};

/** @brief A search result, or an error message (for example "cancelled"). */
using SearchOutcome = std::expected<SearchResult, std::string>;

/** @brief Receives the outcome of an asynchronous search. */
using SearchCallback = std::function<void(SearchOutcome)>;

/**
 * @brief An engine that runs searches in the background.
 *
 * Implementations queue requests and run them one at a time on their own
 * thread(s). All member functions are safe to call from any thread.
 */
class IEngine {
public:
    virtual ~IEngine() = default;

    /**
     * @brief Queues a search.
     * @param request The search to run.
     * @param done Called exactly once with the result or an error, including
     *        "cancelled". Real engines call it on their worker thread, so it
     *        must not assume it runs on the caller's thread.
     */
    virtual void search_async(SearchRequest request, SearchCallback done) = 0;

    /**
     * @brief Drops every queued search and stops the running one.
     *
     * The dropped searches' callbacks get "cancelled".
     */
    virtual void cancel_pending() = 0;

    /**
     * @brief The same search as search_async, as a std::future.
     *
     * Built on search_async, so each engine implements only one way of searching.
     * @param request The search to run.
     * @return A future holding the result.
     * @throws std::runtime_error From future::get(), carrying the error message,
     *         if the search fails or is cancelled.
     */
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
