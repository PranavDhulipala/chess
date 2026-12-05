#pragma once
// VariantRouter (track 13): one IEngine in front of two. Searches go to the
// primary engine when it plays the request's variant, otherwise to the
// fallback. The app puts Stockfish first and our own engine second, so the
// coach, the evaluation bar and the practice opponent keep working in
// crazyhouse, atomic, ... without the callers knowing which engine answers.
//
//   VariantRouter coach(stockfish, own);
//   coach.search_async({.fen = ..., .variant = Variant::Atomic}, done);  // -> own

#include <string>

#include "engine/engine.hpp"

namespace chess {

class VariantRouter final : public IEngine {
public:
    // `fallback` may be null: then only the primary's variants are played.
    VariantRouter(IEngine& primary, IEngine* fallback) : primary_(primary), fallback_(fallback) {}

    // Which engine would play `v` (nullptr: neither).
    IEngine* route(Variant v) const {
        // BEGIN SOLUTION(track13): The primary if it supports v, else the fallback if it does, else nobody.
        if (primary_.supports(v)) return &primary_;
        if (fallback_ && fallback_->supports(v)) return fallback_;
        return nullptr;
        // STUB (void)v;
        // STUB return &primary_;
        // END SOLUTION
    }

    bool supports(Variant v) const override { return route(v) != nullptr; }

    void search_async(SearchRequest request, SearchCallback done) override {
        if (IEngine* e = route(request.variant)) return e->search_async(std::move(request), std::move(done));
        done(std::unexpected(std::string("no engine plays ") + std::string(variant_name(request.variant))));
    }
    void stop() override {
        primary_.stop();
        if (fallback_) fallback_->stop();
    }
    void cancel_pending() override {
        primary_.cancel_pending();
        if (fallback_) fallback_->cancel_pending();
    }

private:
    IEngine& primary_;
    IEngine* fallback_;
};

}  // namespace chess
