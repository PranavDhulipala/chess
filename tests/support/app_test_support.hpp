/**
 * @file app_test_support.hpp
 * @brief Test doubles for the app layer: an executor the test drains by
 *        hand, and an engine that answers only when the test says so.
 */
#pragma once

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

/** @brief An Executor that collects posted tasks until the test runs them with drain(). */
class ManualExecutor final : public Executor {
public:
    /** @brief Queues `task`. */
    void post(Task task) override { tasks_.push_back(std::move(task)); }
    /** @brief Records `delay` (see delays()) and queues `task` without waiting: the next drain() runs it. */
    void post_after(std::chrono::milliseconds delay, Task task) override {
        delays_.push_back(delay);
        tasks_.push_back(std::move(task));
    }
    /**
     * @brief Runs queued tasks in order, including ones they post, until none are left.
     * @return How many ran; at most 10,000, so a task that keeps reposting itself can't hang the test.
     */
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
    /** @brief How many tasks are queued. */
    std::size_t pending() const { return tasks_.size(); }
    /** @brief Every delay passed to post_after(), in order. */
    const std::vector<std::chrono::milliseconds>& delays() const { return delays_; }

private:
    std::deque<Task> tasks_;
    std::vector<std::chrono::milliseconds> delays_;
};

/**
 * @brief An engine that holds every search until the test answers it.
 *
 * Callbacks run on the test's thread, like a real engine's run on an engine
 * thread: the code under test must not assume anything about *when* they come.
 * The answering functions take the oldest search; calling them with none
 * pending is undefined behaviour.
 */
class ManualEngine final : public IEngine {
public:
    /** @brief A search waiting for the test's answer. */
    struct Pending {
        SearchRequest request;
        SearchCallback done;
    };

    /** @brief Holds the search until reply(), answer(), fail() or cancel_pending(). */
    void search_async(SearchRequest request, SearchCallback done) override {
        pending_.push_back({std::move(request), std::move(done)});
    }
    /** @brief Does nothing: a held search only ends when the test answers it. */
    /** @brief Fails every held search with "cancelled" and counts the call. */
    void cancel_pending() override {
        ++cancels_;
        auto all = std::exchange(pending_, {});
        for (auto& p : all) p.done(std::unexpected(std::string("cancelled")));
    }


    /** @brief How many searches are held. */
    std::size_t pending() const { return pending_.size(); }
    /** @brief The request of the `i`-th held search, oldest first; throws std::out_of_range if there is none. */
    const SearchRequest& request(std::size_t i = 0) const { return pending_.at(i).request; }
    /** @brief How many times cancel_pending() was called. */
    int cancels() const { return cancels_; }

    /**
     * @brief Answers the oldest search with a one-line result.
     * @param uci The best move; empty for the position's first legal move.
     * @param score The line's score, from the side to move's view.
     */
    void reply(std::string uci = {}, Score score = Score::cp(0)) {
        auto p = std::move(pending_.front());
        pending_.erase(pending_.begin());
        const auto pos = Position::from_fen(p.request.fen);
        if (uci.empty()) uci = to_uci(pos->legal_moves().front());
        SearchResult r;
        r.bestmove = uci;
        r.lines.push_back({.depth = 10, .multipv = 1, .score = score, .pv = {uci}});
        p.done(std::move(r));
    }
    /** @brief Answers the oldest search with exactly `r`. */
    void answer(SearchResult r) {
        auto p = std::move(pending_.front());
        pending_.erase(pending_.begin());
        p.done(std::move(r));
    }
    /** @brief Fails the oldest search with the error `why`. */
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
