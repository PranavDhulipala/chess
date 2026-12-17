/**
 * @file search.hpp
 * @brief The search: iterative deepening, alpha-beta in negamax form with
 *        principal variation search, quiescence search, move ordering,
 *        null-move pruning and late-move reductions, over a shared
 *        transposition table, on N threads ("Lazy SMP").
 *
 *     Search::go() ──► main worker (thread of the caller)  ┐
 *                      helper worker 1 (std::jthread)      ├── shared TT (lock-free)
 *                      helper worker N-1                   ┘   shared stop flag
 *
 * Lazy SMP: every thread searches the same root, independently, with no work
 * splitting at all. They help each other only through the table: one thread's
 * results become another's cutoffs and move ordering. Helpers start at
 * different depths so they don't walk in lockstep. Simple, and it scales about
 * as well as far cleverer schemes.
 *
 * MultiPV (Limits::multipv = N): each depth searches the root N times, each
 * time without the moves the earlier searches chose, so line 2 is the best
 * move that isn't line 1's, and so on. That costs about N times the work.
 *
 * Every pruning/ordering feature can be switched off (Features), so each one
 * can be measured: nodes to reach a depth.
 *
 * Dependencies: core only. Evaluation comes in through Evaluator (PeSTO, or
 * NNUE through nnue_evaluator.hpp).
 */
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <span>
#include <stop_token>
#include <vector>

#include "core/position.hpp"
#include "search/evaluator.hpp"
#include "search/score.hpp"
#include "search/tt.hpp"

namespace chess::search {

/** @brief Switches for each pruning and move-ordering technique, all on by default. */
struct Features {
    bool transposition_table = true;  // probe for cutoffs and the best move (stores always happen)
    bool quiescence = true;           // resolve captures at the horizon (off: evaluate at depth 0)
    bool pvs = true;                  // null-window search for all moves but the first
    bool mvv_lva = true;              // order captures: most valuable victim, least valuable attacker
    bool killers = true;              // quiet moves that caused a cutoff at the same ply
    bool history = true;              // quiet moves that caused cutoffs anywhere
    bool null_move = true;            // null-move pruning
    bool late_move_reductions = true; // search late quiet moves less deep
};

/** @brief The time unit of the search's limits and reports. */
using Millis = std::chrono::milliseconds;

/** @brief What to search for. Zero means "not given": no depth, node or time limit. */
struct Limits {
    int depth = 0;                  // maximum depth in plies
    std::uint64_t nodes = 0;        // stop after about this many nodes, all threads together
    Millis movetime{0};             // thinking time, 10 ms of it kept for the work around the search
    std::vector<Move> searchmoves;  // only these root moves (empty: all)
    int multipv = 1;                // report the N best root moves, each with its line
};

/** @brief How a Search is set up; fixed for its lifetime. */
struct Options {
    int threads = 1;        // search threads, clamped to 1..256
    std::size_t hash_mb = 16;  // transposition table size in MiB
    Features features{};
};

/** @brief One root move and what the search expects to follow it. */
struct Line {
    int score = 0;          // see score.hpp
    std::vector<Move> pv;   // pv[0] is the root move
};

/** @brief What Search::go() found. */
struct Result {
    Move best{};    // Move{} if there are no legal moves
    int score = 0;  // lines[0]'s
    int depth = 0;  // the deepest completed iteration
    std::uint64_t nodes = 0;  // all threads
    std::vector<Move> pv;     // lines[0]'s
    std::vector<Line> lines;  // best first; min(multipv, legal moves) of them (none if no legal moves)
};

/**
 * @brief The depth cap that weakens the engine for the app's levels.
 *
 * Depth is a crude dial: the levels are only roughly the Elo they name.
 * @param skill_level A Stockfish-style "Skill Level", 0..20 (20 = full strength).
 * @param elo A target Elo, or 0 for none; takes precedence over `skill_level`.
 * @return The maximum depth, or 0 for no cap.
 */
int depth_for_strength(int skill_level, int elo);

class Worker;  // one search thread's state (search.cpp)

/**
 * @brief A multi-threaded alpha-beta search with its own transposition table.
 *
 * One go() at a time. The table, killers and history persist between
 * searches until new_game().
 */
class Search {
public:
    /**
     * @brief Allocates the table and one worker per thread.
     * @param options Threads, table size and features.
     * @param evaluator The evaluation, cloned for each worker; nullptr means PeSTO.
     */
    explicit Search(Options options = {}, std::unique_ptr<Evaluator> evaluator = nullptr);
    ~Search();
    Search(const Search&) = delete;
    Search& operator=(const Search&) = delete;

    /** @brief The evaluator the workers' clones were made from. */
    const Evaluator& evaluator() const { return *evaluator_; }

    /** @brief The options, with the thread count clamped. */
    const Options& options() const { return options_; }

    /**
     * @brief Forgets everything learned (UCI "ucinewgame"): the table, killers, history.
     * @note Call only while no search runs.
     */
    void new_game();

    /**
     * @brief Searches a position and blocks until done.
     * @param root The position to search.
     * @param history The Zobrist keys of the game positions before the root,
     *        oldest first, for repetition detection.
     * @param limits When to stop, and which root moves and how many lines.
     * @param cancel Another way to stop. Unlike stop(), a stop_token can't be
     *        lost if stop is requested before go() has started
     *        (std::stop_source::request_stop).
     * @return The deepest completed iteration's lines. Even when stopped
     *         early, depth 1 always completes, so there is a move whenever
     *         one is legal.
     */
    Result go(const Position& root, std::span<const std::uint64_t> history, const Limits& limits,
              std::stop_token cancel = {});

    /**
     * @brief Ends the running search soon; safe from any thread.
     *
     * go() still returns the best move of the deepest finished iteration.
     * Ignored if no search runs.
     */
    void stop() { stop_.store(true, std::memory_order_relaxed); }

private:
    friend class Worker;

    Options options_;
    std::unique_ptr<Evaluator> evaluator_;
    TranspositionTable tt_;
    std::vector<std::unique_ptr<Worker>> workers_;  // [0] is the main thread's
    std::atomic<bool> stop_{false};  // read by every worker; set by stop(), the limits and go()
};

}  // namespace chess::search
