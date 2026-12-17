/**
 * @file sample.hpp
 * @brief One training sample: the active features of a position from both
 *        perspectives, and the target the network should output.
 */
#pragma once

#include <array>
#include <cstdint>

#include "core/position.hpp"
#include "nnue/layout.hpp"

namespace chess::nnue::train {

/** @brief Labels are clipped to +-3000 cp before training: mate-like scores would only add noise. */
inline constexpr int MaxLabelCp = 3000;

/**
 * @brief A position as the network sees it, plus its training target.
 */
struct Sample {
    /** @brief Feature indices from the side to move's perspective (the first `count`). */
    std::array<std::uint16_t, MaxActive> stm{};
    /** @brief Feature indices from the other side's perspective (the first `count`). */
    std::array<std::uint16_t, MaxActive> nstm{};
    /** @brief Number of pieces on the board: the same for both perspectives. */
    std::uint8_t count = 0;
    /** @brief Target output in units of OutputScale (400 cp): clip(cp, +-3000) / 400. */
    float target = 0;
};

/**
 * @brief The training target for a score.
 * @param cp Centipawns from the side to move's view.
 * @return clip(cp, +-MaxLabelCp) / OutputScale.
 */
float target_from_cp(int cp);

/**
 * @brief Builds a sample from a position (uses nnue::active_features).
 * @param pos The position.
 * @param cp Its label, centipawns from the side to move's view.
 * @return The sample.
 */
Sample make_sample(const Position& pos, int cp);

}  // namespace chess::nnue::train
