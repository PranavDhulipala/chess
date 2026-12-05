#pragma once
// A minimal IEngine built from the evaluation plugins: tries every legal move
// and ranks them by the summed plugin scores (a one-ply search). The daemon
// uses it when no UCI engine is configured, and the tests use it because it
// is fast and deterministic.

#include <string>

#include "daemon/plugin_host.hpp"
#include "engine/engine.hpp"

namespace chess::daemon {

class PluginEngine final : public IEngine {
public:
    explicit PluginEngine(const PluginHost& plugins) : plugins_(plugins) {}

    // Answers immediately, on the calling thread.
    void search_async(SearchRequest request, SearchCallback done) override;
    void stop() override {}
    void cancel_pending() override {}

    // The sum of every plugin's evaluation, from White's point of view.
    static int evaluate(const PluginHost& plugins, const std::string& fen);

private:
    const PluginHost& plugins_;
};

}  // namespace chess::daemon
