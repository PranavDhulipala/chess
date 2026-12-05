#pragma once
// What kind of game the player chose (track 13): the model behind a "new
// game" screen. No UI, no engine: a value that says what to set up, plus the
// pieces that need logic (time-control presets and speeds, the side for
// "random", the start position for a variant or handicap game).
//
//   GameMode m = GameMode::vs_computer(5, Side::Random, TimeControl{3min, 2s});
//   m.validate();                 // std::expected<void, std::string>
//   Color me = m.resolve_side(rng);
//   auto start = m.start_position(rng);   // variant / handicap / 960 shuffle
//   ChessClock clock = m.make_clock(steady);
//
// The clock is the one of track 7 (app/clock.hpp). Correspondence games
// (days per move) are stored in the game database of track 12 and played
// online through track 8; this model only describes them.

#include <chrono>
#include <cstdint>
#include <expected>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>

#include "app/clock.hpp"
#include "app/handicap.hpp"
#include "core/position.hpp"
#include "core/variant.hpp"

namespace chess {

enum class Side : std::uint8_t { White, Black, Random };

enum class Speed : std::uint8_t { Bullet, Blitz, Rapid, Classical, Correspondence };
std::string_view to_string(Speed s);

// Estimated game length = base + 40 * increment (40 moves is a typical game):
// under 3 minutes bullet, under 8 blitz, under 25 rapid, else classical.
Speed classify(const TimeControl& tc);

struct TimeControlPreset {
    std::string_view label;  // "3+2"
    TimeControl tc;
    Speed speed() const { return classify(tc); }
};
// Bullet 1+0, 2+1; blitz 3+0, 3+2, 5+0; rapid 10+0, 15+10; classical 30+0.
std::span<const TimeControlPreset> time_control_presets();

// "3+2", "15+10", "0.5+0" (minutes + seconds). nullopt if malformed.
std::optional<TimeControl> parse_time_control(std::string_view text);
std::string format_time_control(const TimeControl& tc);  // "3+2"; "-" if no clock

enum class ModeKind : std::uint8_t {
    VsComputer,      // standard chess against an engine
    Variant,         // a variant against an engine (one that supports() it)
    Handicap,        // odds game against an engine
    Practice,        // a scenario (app/practice.hpp)
    Puzzles,         // the lesson puzzles one by one, untimed
    PuzzleRun,       // as many puzzles as you can in N minutes; 3 strikes and out
    Analysis,        // a free board, both sides by hand, engine lines on demand
    Online,          // against a person through the server (track 8)
    Correspondence,  // online, days per move, kept in the game database (track 12)
};
std::string_view to_string(ModeKind k);

struct GameMode {
    ModeKind kind = ModeKind::VsComputer;
    Side side = Side::White;
    int level = 5;                              // 1..11 (levels()), for engine opponents
    std::optional<TimeControl> time;            // none: no clock
    Variant variant = Variant::Standard;
    Handicap handicap = Handicap::None;
    Color handicap_giver = Color::White;        // usually the engine
    std::string scenario_id;                    // Practice
    std::chrono::minutes puzzle_minutes{3};     // PuzzleRun
    int strikes = 3;                            // PuzzleRun
    int correspondence_days = 3;                // Correspondence: days per move
    bool rated = false;                         // Online

    static GameMode vs_computer(int level, Side side, std::optional<TimeControl> tc = std::nullopt);
    static GameMode variant_game(Variant v, int level, Side side, std::optional<TimeControl> tc = std::nullopt);
    static GameMode handicap_game(Handicap h, int level, Side side);
    static GameMode practice(std::string scenario_id);
    static GameMode puzzles();
    static GameMode puzzle_run(std::chrono::minutes minutes, int strikes = 3);
    static GameMode analysis(Variant v = Variant::Standard);
    static GameMode online(TimeControl tc, bool rated = false);
    static GameMode correspondence(int days_per_move);

    // Does the combination make sense? (A variant mode with a variant, a
    // positive puzzle time, a correspondence game without a clock, ...)
    std::expected<void, std::string> validate() const;

    bool needs_engine() const;   // an engine opponent
    bool uses_clock() const { return time.has_value() && time->enabled(); }
    std::optional<Speed> speed() const;

    // The learner's colour: White / Black, or a coin flip for Random.
    Color resolve_side(std::mt19937& rng) const;
    // The position to start from: the variant's start (a random Chess960
    // layout), or the handicap position. Practice and puzzles start from
    // their own positions: for those this is just the normal start.
    std::expected<Position, std::string> start_position(std::mt19937& rng) const;
    // A clock for this mode (disabled when there is no time control).
    ChessClock make_clock(const ClockSource& source) const;

    // "Blitz 3+2 · Three-check vs computer (level 5) · you play Random"
    std::string describe() const;
};

}  // namespace chess
