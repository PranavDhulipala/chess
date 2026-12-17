/**
 * @file levels.hpp
 * @brief Opponent levels: weak ones use Stockfish's "Skill Level", stronger
 *        ones its Elo limiter, the last one is full strength.
 */
#pragma once

#include <array>
#include <chrono>
#include <string_view>

#include "engine/engine.hpp"

namespace chess {

/** @brief One opponent level. */
struct Level {
    std::string_view name;               // "5: ~1350 Elo"
    Strength strength;
    std::chrono::milliseconds movetime;  // search time per move
};

/**
 * @brief The opponent levels, weakest first.
 * @return The table; GameSettings::level indexes it from 0.
 */
inline const std::array<Level, 11>& levels() {
    using std::chrono::milliseconds;
    static const std::array<Level, 11> table{{
        {"1: Beginner", Strength::skill(0), milliseconds(50)},
        {"2: Novice", Strength::skill(2), milliseconds(80)},
        {"3: Casual", Strength::skill(4), milliseconds(120)},
        {"4: Improving", Strength::skill(6), milliseconds(200)},
        {"5: ~1350 Elo", Strength::rating(1350), milliseconds(300)},
        {"6: ~1500 Elo", Strength::rating(1500), milliseconds(300)},
        {"7: ~1700 Elo", Strength::rating(1700), milliseconds(400)},
        {"8: ~1900 Elo", Strength::rating(1900), milliseconds(500)},
        {"9: ~2200 Elo", Strength::rating(2200), milliseconds(700)},
        {"10: ~2500 Elo", Strength::rating(2500), milliseconds(800)},
        {"11: Full strength", Strength::full(), milliseconds(1500)},
    }};
    return table;
}

}  // namespace chess
