#pragma once
// OwnEngine: our search behind the app's IEngine interface, in-process (no
// child process, no UCI text in between). The app, the coach code and the
// match runner can use it exactly like UciEngine (track 4):
//
//   caller ──search_async()──► queue ──► worker thread: Search::go() ──► callback
//
// Lives in its own library (chess_own_engine) because it joins two worlds:
// chess_search (core only) and chess_engine (IEngine).
//
// Strength: Strength::skill / Strength::rating become a depth cap (see
// search::depth_for_strength). Only one line is reported, even with multipv > 1.

#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>

#include "engine/engine.hpp"
#include "search/search.hpp"
#include "util/blocking_queue.hpp"

namespace chess {

class OwnEngine final : public IEngine {
public:
    // `evaluator`: nullptr is PeSTO; search::make_evaluator() builds NNUE.
    explicit OwnEngine(search::Options options = {}, std::unique_ptr<search::Evaluator> evaluator = nullptr);
    ~OwnEngine() override;
    OwnEngine(const OwnEngine&) = delete;
    OwnEngine& operator=(const OwnEngine&) = delete;

    void search_async(SearchRequest request, SearchCallback done) override;
    void stop() override;
    void cancel_pending() override;
    // Track 13: every Variant (the rules come from Position; the search scores
    // variant wins as mates and the evaluation adds variant terms).
    bool supports(Variant) const override { return true; }

    // Starts a fresh game: clears the transposition table and history (call
    // only between searches, as UCI's "ucinewgame").
    void new_game();
    std::string name() const { return "ChessCpp"; }
    std::string_view evaluation() const { return search_.evaluator().name(); }
    const search::Options& options() const { return search_.options(); }

private:
    struct Pending {
        SearchRequest request;
        SearchCallback done;
    };
    void worker_loop();
    SearchOutcome run(const SearchRequest& request, std::stop_token cancel);

    search::Search search_;
    BlockingQueue<Pending> requests_{64};
    std::mutex stop_mutex_;
    std::stop_source current_;  // the running search's; stop() requests it
    std::jthread worker_;       // last member: started last, joined first
};

}  // namespace chess
