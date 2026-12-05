#pragma once
// UciEngine: runs a UCI engine (Stockfish) as a child process and serves
// searches from a queue.
//
//   caller threads ──search_async()──► requests_ (bounded queue)
//                                          │
//                                    worker thread: sends "position"/"go",
//                                    collects "info" lines until "bestmove",
//                                    calls the callback
//                                          ▲
//   reader thread: read_line() ──► lines_ (queue)
//
// Why two threads? The worker must be able to *wait with a timeout*: if the
// engine hangs, a blocking read would hang the worker forever. The reader
// does the blocking reads and the worker waits on a queue with pop_for().
//
// If the engine crashes or hangs, the worker kills it, starts a new one and
// carries on with the next request.

#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "engine/engine.hpp"
#include "platform/process.hpp"
#include "security/sandbox.hpp"
#include "util/blocking_queue.hpp"

namespace chess {

class UciEngine final : public IEngine {
public:
    struct Options {
        std::filesystem::path exe;
        int threads = 1;
        int hash_mb = 16;
        std::chrono::milliseconds startup_timeout{10'000};
        std::chrono::milliseconds search_margin{5'000};  // extra time allowed beyond movetime
        // Track 11: run the engine in a sandbox (Linux only: capabilities
        // dropped, no_new_privs, seccomp allowlist). Elsewhere start() fails.
        std::optional<security::SandboxPolicy> sandbox{};
    };

    static std::expected<std::unique_ptr<UciEngine>, std::string> start(Options options);
    ~UciEngine() override;

    UciEngine(const UciEngine&) = delete;
    UciEngine& operator=(const UciEngine&) = delete;

    void search_async(SearchRequest request, SearchCallback done) override;
    void stop() override;
    void cancel_pending() override;
    // Standard chess and Chess960 (sent as UCI_Chess960, the option every
    // major UCI engine has). Other variants need a variant engine.
    bool supports(Variant v) const override { return v == Variant::Standard || v == Variant::Chess960; }

    std::string name() const;   // from "id name ..."
    int restarts() const;       // how many times the engine had to be restarted

private:
    explicit UciEngine(Options options);

    struct Pending {
        SearchRequest request;
        SearchCallback done;
    };

    // One running engine process plus the thread that reads its output.
    struct Session {
        ChildProcess process;
        BlockingQueue<std::string> lines{4096};
        std::jthread reader;
        explicit Session(ChildProcess p) : process(std::move(p)) {}
        ~Session();
    };

    std::expected<void, std::string> launch();  // start a process and do the UCI handshake
    void shutdown_session();
    void worker_loop(std::stop_token stop);
    SearchOutcome run_search(const SearchRequest& request);
    bool send(std::string_view command);
    std::optional<std::string> wait_for_line(std::string_view prefix, std::chrono::milliseconds timeout);
    void set_option(const std::string& name, const std::string& value);
    void apply_strength(const Strength& s);

    Options options_;
    BlockingQueue<Pending> requests_{256};

    mutable std::mutex session_mutex_;  // guards session_ (the pointer) and writes to the engine
    std::unique_ptr<Session> session_;
    std::map<std::string, std::string> option_cache_;  // worker thread only
    std::string name_;
    int restarts_ = 0;

    std::jthread worker_;  // last member: started last, joined first
};

}  // namespace chess
