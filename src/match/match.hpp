#pragma once
// Engine-vs-engine matches (track 9): play many games between two IEngines
// from a set of opening positions, each opening twice with colours swapped
// (so neither side profits from a lucky opening), several games at once, and
// stop early when the SPRT decides.
//
// Any IEngine can play: OwnEngine in-process (with features switched off for
// an A/B test), our UCI binary or Stockfish through UciEngine.

#include <atomic>
#include <chrono>
#include <expected>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "core/game.hpp"
#include "engine/engine.hpp"
#include "match/sprt.hpp"

namespace chess::match {

struct Player {
    std::string name;
    std::function<std::unique_ptr<IEngine>()> make;  // one engine per concurrent game
    Strength strength = Strength::full();
};

struct Settings {
    int games = 100;                         // upper bound (rounded up to an even number)
    int concurrency = 1;                     // games played at the same time
    std::chrono::milliseconds movetime{50};  // per move
    int max_plies = 300;                     // then a draw
    bool sprt = false;                       // stop as soon as the SPRT decides
    double elo0 = 0, elo1 = 10, alpha = 0.05, beta = 0.05;
    // Adjudication (saves time, both engines must agree for a few plies):
    int resign_cp = 1000;     // |score| >= this for `resign_plies` plies in a row: a win
    int resign_plies = 6;
    int draw_after_ply = 80;  // after this ply, |score| <= draw_cp for `draw_plies` plies: a draw
    int draw_cp = 10;
    int draw_plies = 12;
};

struct GameRecord {
    std::string opening_fen;
    bool a_white = true;
    Outcome outcome = Outcome::Draw;  // from White's point of view
    std::string reason;
    std::vector<std::string> moves;   // UCI
};

struct Progress {
    WDL wdl;  // from player A's point of view
    double llr = 0;
    SprtDecision decision = SprtDecision::Continue;
    const GameRecord* last = nullptr;
};

struct MatchResult {
    WDL wdl;
    double llr = 0;
    SprtDecision decision = SprtDecision::Continue;
    std::vector<GameRecord> games;
};

// Lines of UCI moves from the start position ("e2e4 e7e5 g1f3"), or FENs.
// Blank lines and lines starting with '#' are skipped. Returns the FENs.
std::expected<std::vector<std::string>, std::string> parse_openings(std::string_view text);

// Plays one game; `white` moves first from `start_fen`.
GameRecord play_game(IEngine& white, IEngine& black, const std::string& start_fen, const Settings& settings,
                     Strength white_strength, Strength black_strength);

MatchResult run_match(const Player& a, const Player& b, std::span<const std::string> openings,
                      const Settings& settings, const std::function<void(const Progress&)>& on_game = {});

}  // namespace chess::match
