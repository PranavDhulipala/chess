/**
 * @file own_engine.hpp
 * @brief OwnEngine: the in-house search behind the app's IEngine interface,
 *        in-process (no child process, no UCI text in between).
 *
 * The app, the coach code and the match runner can use it exactly like UciEngine:
 *
 *     caller ──search_async()──► queue ──► worker thread: Search::go() ──► callback
 *
 * It lives in its own library (chess_own_engine) because it joins two worlds:
 * chess_search (core only) and chess_engine (IEngine).
 *
 * Strength: Strength::skill / Strength::rating become a depth cap (see
 * search::depth_for_strength). SearchRequest::multipv = N reports the N best
 * root moves (fewer if there aren't that many), like a UCI engine's MultiPV.
 */
#pragma once

#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>

#include "engine/engine.hpp"
#include "search/search.hpp"
#include "util/blocking_queue.hpp"

namespace chess {

/**
 * @brief An IEngine that runs search::Search on its own worker thread.
 *
 * Searches run one at a time, in the order they were queued. search_async(),
 * stop() and cancel_pending() are safe to call from any thread.
 */
class OwnEngine final : public IEngine {
public:
    /**
     * @brief Starts the worker thread.
     * @param options Threads, hash size and search features.
     * @param evaluator The evaluation; nullptr means PeSTO. search::make_evaluator() builds NNUE.
     */
    explicit OwnEngine(search::Options options = {}, std::unique_ptr<search::Evaluator> evaluator = nullptr);

    /** @brief Cancels queued searches, stops the running one and joins the worker. */
    ~OwnEngine() override;
    OwnEngine(const OwnEngine&) = delete;
    OwnEngine& operator=(const OwnEngine&) = delete;

    /**
     * @brief Queues a search (see IEngine::search_async).
     * @param request The search. Search moves that are not legal in `fen` are ignored.
     * @param done Called once on the worker thread; called at once, on the
     *        caller's thread, with "cancelled" if the engine is shutting down.
     * @note Blocks while 64 searches are already queued.
     */
    void search_async(SearchRequest request, SearchCallback done) override;

    /** @brief Ends the running search soon; it still reports its best move. */
    void stop();

    /** @brief Fails every queued search with "cancelled" and stops the running one. */
    void cancel_pending() override;

    /**
     * @brief Starts a fresh game: clears the transposition table and history,
     *        like UCI's "ucinewgame".
     * @note Not synchronised with the worker: call it only while no search runs.
     */
    void new_game();

    /** @brief The engine's name, as a UCI engine would report it. */
    std::string name() const { return "Chess"; }

    /** @brief The evaluator's name ("PeSTO", "NNUE"). */
    std::string_view evaluation() const { return search_.evaluator().name(); }

    /** @brief The search options, with the thread count clamped to what is used. */
    const search::Options& options() const { return search_.options(); }

private:
    /** @brief A queued search and the callback waiting for it. */
    struct Pending {
        SearchRequest request;
        SearchCallback done;
    };

    /** @brief The worker thread: runs queued searches until the queue closes. */
    void worker_loop();

    /**
     * @brief Runs one search and converts its result for the app.
     * @param request The search.
     * @param cancel Stops the search when requested.
     * @return The result, or an error for an invalid FEN.
     */
    SearchOutcome run(const SearchRequest& request, std::stop_token cancel);

    search::Search search_;
    BlockingQueue<Pending> requests_{64};
    std::mutex stop_mutex_;     // guards current_
    std::stop_source current_;  // the running search's; stop() requests it
    // Last member: started last, joined first (in ~OwnEngine).
    std::jthread worker_;
};

}  // namespace chess
