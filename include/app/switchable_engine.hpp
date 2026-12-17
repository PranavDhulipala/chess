/**
 * @file switchable_engine.hpp
 * @brief One IEngine reference for the GameController whose target can change
 *        between games: Stockfish or our own engine.
 *
 * The GameController holds IEngine& for its whole life; the window swaps
 * what is behind it (strategy pattern).
 */
#pragma once

#include <atomic>
#include <string>

#include "engine/engine.hpp"

namespace chess {

/** @brief An IEngine that forwards every call to a target that can be swapped. */
class SwitchableEngine final : public IEngine {
public:
    /**
     * @brief Creates the engine.
     * @param target The engine to forward to, not owned; nullptr for none
     *        (searches then fail with "no opponent engine").
     */
    explicit SwitchableEngine(IEngine* target = nullptr) : target_(target) {}

    /**
     * @brief Swaps the target. The old target's pending searches are
     *        cancelled; their callbacks report "cancelled", which the
     *        GameController drops as stale.
     * @param target The new target, not owned; nullptr for none.
     * @note Call on the owner thread, between games.
     */
    void set_target(IEngine* target) {
        IEngine* old = target_.exchange(target);
        if (old && old != target) old->cancel_pending();
    }
    /** @brief The current target (nullptr if none). */
    IEngine* target() const { return target_.load(); }

    void search_async(SearchRequest request, SearchCallback done) override {
        if (IEngine* t = target_.load()) t->search_async(std::move(request), std::move(done));
        else done(std::unexpected(std::string("no opponent engine")));
    }
    void cancel_pending() override {
        if (IEngine* t = target_.load()) t->cancel_pending();
    }

private:
    std::atomic<IEngine*> target_;
};

}  // namespace chess
