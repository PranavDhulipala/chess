#pragma once
// Test doubles for the app layer: an executor the test drains by hand, and an
// engine that answers only when the test says so.

#include <deque>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "app/executor.hpp"
#include "core/notation.hpp"
#include "core/position.hpp"
#include "engine/engine.hpp"

namespace chess::testing {

// Collects posted tasks; run them with drain(). Delays are recorded, not waited for.
class ManualExecutor final : public Executor {
public:
    void post(Task task) override { tasks_.push_back(std::move(task)); }
    void post_after(std::chrono::milliseconds delay, Task task) override {
        delays_.push_back(delay);
        tasks_.push_back(std::move(task));
    }
    // Runs tasks (including ones they post) until none are left. Returns how many ran.
    int drain() {
        int n = 0;
        while (!tasks_.empty() && n < 10'000) {
            auto t = std::move(tasks_.front());
            tasks_.pop_front();
            t();
            ++n;
        }
        return n;
    }
    std::size_t pending() const { return tasks_.size(); }
    const std::vector<std::chrono::milliseconds>& delays() const { return delays_; }

private:
    std::deque<Task> tasks_;
    std::vector<std::chrono::milliseconds> delays_;
};

// Holds every search until the test answers it. Callbacks run on the test's
// thread, like a real engine's run on an engine thread: the code under test
// must not assume anything about *when* they come.
class ManualEngine final : public IEngine {
public:
    struct Pending {
        SearchRequest request;
        SearchCallback done;
    };

    void search_async(SearchRequest request, SearchCallback done) override {
        pending_.push_back({std::move(request), std::move(done)});
    }
    void stop() override {}
    void cancel_pending() override {
        ++cancels_;
        auto all = std::exchange(pending_, {});
        for (auto& p : all) p.done(std::unexpected(std::string("cancelled")));
    }

    bool supports(Variant) const override { return true; }  // track 13: plays whatever it is told

    std::size_t pending() const { return pending_.size(); }
    const SearchRequest& request(std::size_t i = 0) const { return pending_.at(i).request; }
    int cancels() const { return cancels_; }

    // Answers the oldest search with `uci` (or the first legal move) and `score`.
    void reply(std::string uci = {}, Score score = Score::cp(0)) {
        auto p = std::move(pending_.front());
        pending_.erase(pending_.begin());
        const auto pos = Position::from_fen(p.request.fen, p.request.variant);
        if (uci.empty()) uci = to_uci(pos->legal_moves().front());
        SearchResult r;
        r.bestmove = uci;
        r.lines.push_back({.depth = 10, .multipv = 1, .score = score, .pv = {uci}});
        p.done(std::move(r));
    }
    void fail(std::string why) {
        auto p = std::move(pending_.front());
        pending_.erase(pending_.begin());
        p.done(std::unexpected(std::move(why)));
    }

private:
    std::vector<Pending> pending_;
    int cancels_ = 0;
};

}  // namespace chess::testing
