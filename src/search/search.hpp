#pragma once
// The search (track 9): iterative deepening, alpha-beta in negamax form with
// principal variation search, quiescence search, move ordering, null-move
// pruning and late-move reductions, over a shared transposition table, on N
// threads ("Lazy SMP").
//
//   Search::go() ──► main worker (thread of the caller)  ┐
//                    helper worker 1 (std::jthread)      ├── shared TT (lock-free)
//                    helper worker N-1                   ┘   shared stop flag
//
// Lazy SMP: every thread searches the *same* root, independently, with no
// work splitting at all. They help each other only through the table: one
// thread's results become another's cutoffs and move ordering. Helpers start
// at different depths so they don't walk in lockstep. Simple, and it scales
// about as well as far cleverer schemes.
//
// Every pruning/ordering feature can be switched off (Features), so each one
// can be measured: nodes to reach a depth, and Elo in a match (chess_match).
//
// Dependencies: core only. Evaluation comes in through `Evaluator` (PeSTO,
// or NNUE through nnue_evaluator.hpp).

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <stop_token>
#include <vector>

#include "core/position.hpp"
#include "search/evaluator.hpp"
#include "search/score.hpp"
#include "search/time_manager.hpp"
#include "search/tt.hpp"

namespace chess::search {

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

struct Options {
    int threads = 1;
    std::size_t hash_mb = 16;
    Features features{};
};

// One completed iteration, reported to the caller (UCI "info").
struct Info {
    int depth = 0;
    int seldepth = 0;
    int score = 0;  // see score.hpp
    std::uint64_t nodes = 0;
    Millis time{0};
    int hashfull = 0;
    std::vector<Move> pv;
};

struct Result {
    Move best{};    // Move{} if there are no legal moves
    Move ponder{};  // the expected reply, if known
    int score = 0;
    int depth = 0;
    std::uint64_t nodes = 0;  // all threads
    Millis time{0};
    std::vector<Move> pv;
};

using InfoCallback = std::function<void(const Info&)>;

// Weakening, for the app's levels: a depth cap (0 = none) for a Stockfish-style
// "Skill Level" (0..20, 20 = full) or a target Elo (0 = none). Depth is a
// crude dial; the levels are only roughly the Elo they name.
int depth_for_strength(int skill_level, int elo);

class Worker;  // one search thread's state (search.cpp)

class Search {
public:
    explicit Search(Options options = {}, std::unique_ptr<Evaluator> evaluator = nullptr);
    ~Search();
    Search(const Search&) = delete;
    Search& operator=(const Search&) = delete;

    // Set between searches only.
    void set_threads(int threads);
    void set_hash_mb(std::size_t megabytes);
    void set_features(const Features& features) { options_.features = features; }
    // nullptr: PeSTO. Workers lose their killers and history (as after new_game()).
    void set_evaluator(std::unique_ptr<Evaluator> evaluator);
    const Evaluator& evaluator() const { return *evaluator_; }
    const Options& options() const { return options_; }

    // Forget everything learned (UCI "ucinewgame"): the table, killers, history.
    void new_game();

    // Searches `root` and blocks until done. `history` holds the Zobrist keys
    // of the game positions *before* the root (oldest first), for repetition
    // detection. `on_info` is called on the calling thread after each depth.
    // `cancel` is another way to stop: a stop_token can't be lost even if
    // stop is requested before go() has started (std::jthread::request_stop).
    Result go(const Position& root, std::span<const std::uint64_t> history, const Limits& limits,
              const InfoCallback& on_info = {}, std::stop_token cancel = {});

    // Ends the running search soon (from any thread). go() still returns the
    // best move of the deepest finished iteration. (Ignored if no search runs.)
    void stop() { stop_.store(true, std::memory_order_relaxed); }

    const TranspositionTable& tt() const { return tt_; }

private:
    friend class Worker;

    Options options_;
    std::unique_ptr<Evaluator> evaluator_;
    TranspositionTable tt_;
    std::vector<std::unique_ptr<Worker>> workers_;  // [0] is the main thread's
    std::atomic<bool> stop_{false};
};

}  // namespace chess::search
