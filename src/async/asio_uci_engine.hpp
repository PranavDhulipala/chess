#pragma once
// AsioUciEngine: the track 4 engine client, rewritten on standalone Asio with
// C++20 coroutines. Same IEngine interface, same behaviour, same tests.
//
//   any thread ──search_async()──► inbox_ (mutex) ──post──► strand
//                                                             │
//   one io thread runs the io_context; on the strand, one worker coroutine:
//     co_await launch()                     spawn + "uci"/"uciok" handshake
//     loop: take a request, co_await run_search(), call the callback
//   reads:  co_await (async_read_until(stdout) || timer)   <- timeout = race
//   writes: a write queue drained by one writer coroutine
//
// What changed compared with UciEngine (track 4):
// - No reader thread and no line queue: a read can be raced against a timer
//   and cancelled, so the worker reads the pipe directly with a timeout.
// - One thread instead of three, and the state needs no mutex because only
//   the strand touches it. (The inbox still has one: callers are on other
//   threads.)
// - Shutdown and hung engines use Asio cancellation: the destructor emits a
//   terminal cancellation into the worker coroutine, which reaches the
//   operation it is currently waiting on.
//
// Callbacks run on the io thread, so they must not block for long.

#include <chrono>
#include <expected>
#include <filesystem>
#include <memory>
#include <string>

#include "engine/engine.hpp"

namespace chess::async {

class AsioUciEngine final : public IEngine {
public:
    struct Options {
        std::filesystem::path exe;
        int threads = 1;
        int hash_mb = 16;
        std::chrono::milliseconds startup_timeout{10'000};
        std::chrono::milliseconds search_margin{5'000};    // extra time allowed beyond movetime
        std::chrono::milliseconds shutdown_grace{2'000};   // how long the destructor waits before cancelling
    };

    static std::expected<std::unique_ptr<AsioUciEngine>, std::string> start(Options options);
    ~AsioUciEngine() override;

    AsioUciEngine(const AsioUciEngine&) = delete;
    AsioUciEngine& operator=(const AsioUciEngine&) = delete;

    void search_async(SearchRequest request, SearchCallback done) override;
    void stop() override;
    void cancel_pending() override;

    std::string name() const;  // from "id name ..."
    int restarts() const;      // how many times the engine had to be restarted

private:
    struct Impl;  // keeps <asio.hpp> out of this header
    explicit AsioUciEngine(Options options);
    std::unique_ptr<Impl> impl_;
};

}  // namespace chess::async
