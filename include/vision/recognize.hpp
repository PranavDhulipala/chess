/**
 * @file recognize.hpp
 * @brief Screenshot to position: finds the board, classifies its 64 squares
 *        and guesses which side is at the bottom.
 */
#pragma once

#include <array>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include "core/types.hpp"
#include "vision/image.hpp"
#include "vision/square_net.hpp"

namespace chess::vision {

// The trained classifier's file name (in src/vision/, and next to the app in vision/).
inline constexpr std::string_view WeightsFileName = "chess-squares.cvsn";

/**
 * @brief What a screenshot shows.
 */
struct Recognition {
    std::array<Piece, 64> pieces{};  // by Square (a1 = 0)
    BoardRect board;                 // where the squares are in the picture
    bool white_at_bottom = true;     // the guessed orientation
    int piece_count = 0;
};

/**
 * @brief Reads the position in a screenshot of a 2D board. White is taken
 *        to be at the bottom if White's pieces (the king counting most) sit
 *        lower in the picture than Black's.
 * @param image The screenshot.
 * @param net The square classifier.
 * @return The position, or why no board was found.
 */
std::expected<Recognition, std::string> recognize(const Image& image, const SquareNet& net);

/**
 * @brief Looks for the classifier's weights: next to the app (in vision/),
 *        in the install's share/chess/vision, then in the source tree.
 * @param app_dir The directory of the running program.
 * @return The first file that exists.
 */
std::optional<std::filesystem::path> find_weights(const std::filesystem::path& app_dir);

}  // namespace chess::vision
