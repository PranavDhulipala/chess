/**
 * @file render.hpp
 * @brief Synthetic board pictures for training and testing the screenshot
 *        reader: random positions drawn with many piece sets, board colours,
 *        highlights, arrows and coordinates, alone or inside a window with
 *        a side panel, then blurred, JPEG-compressed and noised.
 *
 * Drawn with Qt (target chess_vision_render, used by vision_train and the
 * tests, never by the app); the interface is Qt-free. A QGuiApplication must
 * exist, for the fonts.
 */
#pragma once

#include <array>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "core/types.hpp"
#include "nnue/train/random.hpp"
#include "vision/image.hpp"

namespace chess::vision {

// The piece set drawn from the app's own font glyphs, as BoardWidget draws them.
inline constexpr std::string_view FontSet = "font";

/**
 * @brief A synthetic picture and where its board is.
 */
struct Picture {
    Image image;
    BoardRect board;
};

/**
 * @brief Draws boards with a fixed list of piece sets.
 */
class BoardRenderer {
public:
    /**
     * @brief Loads the piece sets.
     * @param piece_dir Where scripts/fetch-piece-sets.sh put lichess's sets (<set>/wK.svg, ...).
     * @param sets Set names; FontSet for the app's glyphs. Sets with a missing file are left out.
     */
    BoardRenderer(const std::filesystem::path& piece_dir, const std::vector<std::string>& sets);
    ~BoardRenderer();
    BoardRenderer(const BoardRenderer&) = delete;
    BoardRenderer& operator=(const BoardRenderer&) = delete;

    /**
     * @brief The sets that loaded.
     * @return Their names, in the order render() numbers them.
     */
    const std::vector<std::string>& sets() const;

    /**
     * @brief Draws a position in a random style.
     * @param pieces By Square.
     * @param white_at_bottom The board's orientation.
     * @param set Which of sets() draws the pieces.
     * @param screenshot Inside a window with margins, player bars and a side panel (else the board with a thin border).
     * @param rng Picks the style.
     * @return The picture.
     */
    Picture render(const std::array<Piece, 64>& pieces, bool white_at_bottom, std::size_t set, bool screenshot,
                   nnue::train::Rng& rng) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/**
 * @brief A random position.
 * @param rng The randomness.
 * @param scattered Up to 31 pieces of any kind scattered anywhere, so every
 *        piece is common enough to learn (not a legal position); else a
 *        position from random play.
 * @return The pieces by Square.
 */
std::array<Piece, 64> random_position(nnue::train::Rng& rng, bool scattered);

}  // namespace chess::vision
