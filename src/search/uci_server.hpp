#pragma once
// The engine side of UCI (track 9). Track 4 wrote the *client* (UciEngine
// drives Stockfish); this is the *server*: it reads the GUI's commands and
// answers like Stockfish would, so any UCI GUI (Cute Chess, Arena, our own
// app through UciEngine) can use our engine.
//
//   uci                      -> id name/author, option ..., uciok
//   isready                  -> readyok (answered even while searching)
//   ucinewgame               -> forget the table and history
//   setoption name Hash value 64 / name Threads value 4 / feature switches
//             name UseNNUE value true|false / name EvalFile value <file>
//                            (NNUE by default, if the bundled network loads;
//                            "info string evaluation ..." says what is in use)
//   position startpos|fen <fen> [moves e2e4 ...]
//   go [depth N] [nodes N] [movetime ms] [wtime ms btime ms winc ms binc ms movestogo N] [infinite]
//                            -> info ... (per depth), then bestmove <move> [ponder <move>]
//   stop                     -> the running search ends; its bestmove is sent
//   quit                     -> stops and returns false
// plus two debugging commands: "d" (draw the board) and "bench [depth]".
//
// The search runs on its own std::jthread so the server keeps reading
// commands ("stop", "isready") while it thinks. Output goes through one
// callback, under a mutex, so lines from the two threads never interleave.

#include <functional>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "core/position.hpp"
#include "search/nnue_evaluator.hpp"
#include "search/search.hpp"

namespace chess::search {

class UciServer {
public:
    using Output = std::function<void(std::string_view line)>;

    explicit UciServer(Output out, Options options = {}, EvalChoice eval = {});
    ~UciServer();
    UciServer(const UciServer&) = delete;
    UciServer& operator=(const UciServer&) = delete;

    // Handles one command line. Returns false after "quit".
    bool handle(std::string_view line);
    // Blocks until the running search (if any) has sent its bestmove; an
    // infinite search is stopped first. Every command but "stop", "isready"
    // and "quit" does this before it runs.
    void wait();

    const Position& position() const { return position_; }
    // What the search evaluates with now ("NNUE (...)" or "PeSTO...").
    const std::string& evaluation() const { return eval_description_; }

private:
    void send(std::string_view line);
    void uci();
    void set_option(std::span<const std::string_view> words);
    void set_position(std::span<const std::string_view> words);
    void go(std::span<const std::string_view> words);
    void bench(int depth);
    void stop_search();    // "stop": end the search now
    void apply_eval();     // (re)builds the evaluator from eval_

    Output out_;
    std::mutex out_mutex_;
    Search search_;
    Position position_ = Position::start();
    std::vector<std::uint64_t> history_;  // keys of the positions before position_
    int skill_level_ = 20;  // "Skill Level", "UCI_LimitStrength" + "UCI_Elo": see depth_for_strength
    bool limit_strength_ = false;
    int elo_ = 0;
    bool infinite_ = false;  // the current search is "go infinite"
    EvalChoice eval_;
    Variant variant_ = Variant::Standard;  // track 13: "UCI_Variant" / "UCI_Chess960"
    std::string eval_description_;
    std::jthread thinker_;
};

// UCI "info" line for a finished iteration.
std::string format_info(const Info& info);

}  // namespace chess::search
