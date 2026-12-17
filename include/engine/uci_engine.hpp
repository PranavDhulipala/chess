/**
 * @file uci_engine.hpp
 * @brief UciEngine: runs a UCI engine (Stockfish) as a child process and
 *        serves searches from a queue.
 *
 *     caller threads ──search_async()──► requests_ (bounded queue)
 *                                            │
 *                                      worker thread: sends "position"/"go",
 *                                      collects "info" lines until "bestmove",
 *                                      calls the callback
 *                                            ▲
 *     reader thread: read_line() ──► lines (queue)
 *
 * Why two threads? The worker must be able to wait with a timeout: if the
 * engine hangs, a blocking read would hang the worker forever. The reader
 * does the blocking reads and the worker waits on a queue with pop_for().
 *
 * If the engine crashes or hangs, the worker kills it, starts a new one and
 * carries on with the next request.
 */
#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "engine/engine.hpp"
#include "platform/process.hpp"
#include "util/blocking_queue.hpp"

namespace chess {

/**
 * @brief An IEngine backed by an external UCI engine process.
 *
 * Searches run one at a time on a worker thread. Public member functions are
 * safe to call from any thread.
 */
class UciEngine final : public IEngine {
public:
    /** @brief How to start and drive the engine process. */
    struct Options {
        std::filesystem::path exe;  // the engine executable
        int threads = 1;            // UCI "Threads"
        int hash_mb = 16;           // UCI "Hash", in MiB
        std::chrono::milliseconds startup_timeout{10'000};  // for "uciok" and each "readyok"
        std::chrono::milliseconds search_margin{5'000};     // extra time allowed beyond movetime
    };

    /**
     * @brief Starts the engine process, does the UCI handshake and starts the worker.
     * @param options The executable and its settings.
     * @return The running engine, or a message saying why it could not start.
     */
    static std::expected<std::unique_ptr<UciEngine>, std::string> start(Options options);

    /** @brief Cancels queued searches, stops the worker and quits the process. */
    ~UciEngine() override;

    UciEngine(const UciEngine&) = delete;
    UciEngine& operator=(const UciEngine&) = delete;

    /**
     * @brief Queues a search (see IEngine::search_async).
     * @param request The search to run. An invalid FEN is rejected before it
     *        reaches the engine, because Stockfish may crash on it.
     * @param done Called once on the worker thread; called at once, on the
     *        caller's thread, if the queue is full or the engine is shut down.
     */
    void search_async(SearchRequest request, SearchCallback done) override;

    /** @brief Sends "stop" so the running search reports its best move now. */
    void stop();

    /** @brief Fails every queued search with "cancelled" and stops the running one. */
    void cancel_pending() override;

    /** @brief The engine's name, from its "id name ..." line. */
    std::string name() const;

    /** @brief How many times the engine process had to be restarted after a crash or hang. */
    int restarts() const;

private:
    explicit UciEngine(Options options);

    /** @brief A queued search and the callback waiting for it. */
    struct Pending {
        SearchRequest request;
        SearchCallback done;
    };

    /** @brief One running engine process plus the thread that reads its output. */
    struct Session {
        ChildProcess process;
        BlockingQueue<std::string> lines{4096};  // engine output, filled by `reader`
        std::jthread reader;
        explicit Session(ChildProcess p) : process(std::move(p)) {}
        /** @brief Kills the process and joins the reader. */
        ~Session();
    };

    /**
     * @brief Starts a process and does the UCI handshake ("uci", options, "isready").
     * @return Nothing on success, else why it failed.
     * @note A failed handshake leaves the session in place; the next search
     *       that times out on it replaces it.
     */
    std::expected<void, std::string> launch();

    /** @brief Asks the process to quit, kills it if it doesn't, and drops the session. */
    void shutdown_session();

    /**
     * @brief The worker thread: runs queued searches until the queue closes.
     * @param stop Set by the destructor; remaining searches are then cancelled.
     */
    void worker_loop(std::stop_token stop);

    /**
     * @brief Runs one search on the current session (worker thread only).
     * @param request The search.
     * @return The result, or an error. Errors starting with "engine:" mean the
     *         process crashed or hung and must be restarted.
     */
    SearchOutcome run_search(const SearchRequest& request);

    /**
     * @brief Writes one command line to the engine.
     * @param command The command, without the newline.
     * @return False if there is no session or the write failed.
     */
    bool send(std::string_view command);

    /**
     * @brief Waits for an output line starting with `prefix`, discarding others (worker thread only).
     * @param prefix The start of the wanted line, for example "readyok".
     * @param timeout How long to wait in total.
     * @return The line, or nullopt on timeout or if the engine exited.
     */
    std::optional<std::string> wait_for_line(std::string_view prefix, std::chrono::milliseconds timeout);

    /**
     * @brief Sends "setoption", unless the option already has this value.
     * @param name The UCI option name.
     * @param value The new value.
     */
    void set_option(const std::string& name, const std::string& value);

    /**
     * @brief Sets Skill Level, or UCI_LimitStrength and UCI_Elo, for a strength.
     * @param s The strength wanted.
     */
    void apply_strength(const Strength& s);

    Options options_;
    BlockingQueue<Pending> requests_{256};

    mutable std::mutex session_mutex_;  // guards session_ (the pointer), writes to the engine, name_, restarts_
    std::unique_ptr<Session> session_;
    std::map<std::string, std::string> option_cache_;  // values sent this session; worker thread only
    std::string name_;
    int restarts_ = 0;

    std::jthread worker_;  // last member: started last, joined first
};

}  // namespace chess
