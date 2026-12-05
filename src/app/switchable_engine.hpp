#pragma once
// SwitchableEngine: one IEngine reference for the GameController, whose
// target can change between games: Stockfish, our own engine (track 9), or
// the online opponent (track 8). The GameController holds IEngine& for its
// whole life; the window swaps what is behind it (strategy pattern).
//
// set_target() is called on the owner thread between games. The old
// target's pending searches are cancelled (their callbacks report
// "cancelled", which the GameController drops as stale).

#include <atomic>
#include <string>

#include "engine/engine.hpp"

namespace chess {

class SwitchableEngine final : public IEngine {
public:
    explicit SwitchableEngine(IEngine* target = nullptr) : target_(target) {}

    void set_target(IEngine* target) {
        IEngine* old = target_.exchange(target);
        if (old && old != target) old->cancel_pending();
    }
    IEngine* target() const { return target_.load(); }

    void search_async(SearchRequest request, SearchCallback done) override {
        if (IEngine* t = target_.load()) t->search_async(std::move(request), std::move(done));
        else done(std::unexpected(std::string("no opponent engine")));
    }
    void stop() override {
        if (IEngine* t = target_.load()) t->stop();
    }
    void cancel_pending() override {
        if (IEngine* t = target_.load()) t->cancel_pending();
    }
    // Track 13: whatever the current target plays.
    bool supports(Variant v) const override {
        IEngine* t = target_.load();
        return t != nullptr && t->supports(v);
    }

private:
    std::atomic<IEngine*> target_;
};

}  // namespace chess
