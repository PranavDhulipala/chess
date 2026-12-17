/**
 * @file new_game.hpp
 * @brief The "New game" screen without Qt: what the player picked
 *        (NewGameOptions, stored in the settings) and the step that turns a
 *        pick into a game to start (plan_game).
 *
 *   NewGameOptions o = NewGameOptions::load(store);      // the last choice
 *   o.side = Side::Black;
 *   GameSetup setup = plan_game(o, true, rng);       // Stockfish is installed
 *   // setup.me == Black: the engine moves first.
 *   o.save(store);
 */
#pragma once

#include <cstdint>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>

#include "app/clock.hpp"
#include "app/settings.hpp"

namespace chess {

/** @brief The side the player asks for; Random is resolved by plan_game(). */
enum class Side : std::uint8_t { White, Black, Random };

/** @brief The speed category of a time control. */
enum class Speed : std::uint8_t { Bullet, Blitz, Rapid, Classical };

/**
 * @brief The name of a speed.
 * @param s The speed.
 * @return "Bullet", "Blitz", "Rapid" or "Classical".
 */
std::string_view to_string(Speed s);

/**
 * @brief The speed category of a time control.
 *
 * Estimated game length = base + 40 * increment (40 moves is a typical
 * game): under 3 minutes is bullet, under 8 blitz, under 25 rapid, else classical.
 * @param tc The time control.
 * @return The category.
 */
Speed classify(const TimeControl& tc);

/** @brief A time control offered on the New game screen. */
struct TimeControlPreset {
    std::string_view label;  // "3+2"
    TimeControl tc;
};

/**
 * @brief The preset time controls: bullet 1+0, 2+1; blitz 3+0, 3+2, 5+0;
 *        rapid 10+0, 15+10; classical 30+0.
 * @return The presets, fastest first.
 */
std::span<const TimeControlPreset> time_control_presets();

/**
 * @brief Parses a time control written as minutes + seconds.
 * @param text For example "3+2", "15+10" or "0.5+0".
 * @return The time control, or nullopt if malformed or out of range
 *         (base up to 24 hours, increment up to 600 seconds).
 */
std::optional<TimeControl> parse_time_control(std::string_view text);

/**
 * @brief Formats a time control as parse_time_control() reads it.
 * @param tc The time control.
 * @return "3+2", or "-" if there is no clock.
 */
std::string format_time_control(const TimeControl& tc);

/** @brief Which engine plays: Stockfish or our own. */
enum class EngineKind : std::uint8_t { Stockfish, Own };

/**
 * @brief The engine's name for display.
 * @param e The engine.
 * @return "Stockfish" or "Chess engine".
 */
std::string_view engine_name(EngineKind e);

/** @brief The engine that will play, and why it differs from the one picked. */
struct EngineChoice {
    EngineKind engine = EngineKind::Own;
    std::string note;  // empty: the engine picked plays
};

/**
 * @brief Picks the engine: the preferred one if it is installed, otherwise our own.
 * @param preferred The engine the player picked.
 * @param stockfish_available Whether Stockfish was found.
 * @return The engine, with a sentence saying why if it isn't the preferred one.
 */
EngineChoice choose_engine(EngineKind preferred, bool stockfish_available);

/** @brief What the player picked on the New game screen. Stored under keys starting with "newgame/". */
struct NewGameOptions {
    Side side = Side::White;
    std::optional<TimeControl> time;  // none: untimed
    EngineKind engine = EngineKind::Stockfish;
    int level = 4;                    // 1..11, as levels()

    /**
     * @brief Reads the options. Missing or broken values fall back to the defaults.
     * @param store The settings.
     * @return The options.
     */
    static NewGameOptions load(const SettingsStore& store);
    /**
     * @brief Writes the options.
     * @param store The settings.
     */
    void save(SettingsStore& store) const;
};

/** @brief A game ready to start from the initial position. */
struct GameSetup {
    Color me = Color::White;  // the player's colour (Random resolved)
    EngineKind engine = EngineKind::Own;
    std::string engine_note;  // why the engine is not the one picked (empty: it is)
    std::string description;  // "Blitz 3+2, vs computer (level 5), you play Black"
};

/**
 * @brief Turns the player's pick into a game to start: resolves the side
 *        and picks the engine.
 * @param options What the player picked.
 * @param stockfish_available Whether Stockfish was found.
 * @param rng Decides a Random side.
 * @return The setup.
 */
GameSetup plan_game(const NewGameOptions& options, bool stockfish_available, std::mt19937& rng);

}  // namespace chess
