/**
 * @file board_finder.hpp
 * @brief Finds a digital 8x8 chessboard in a screenshot (lichess, chess.com,
 *        this app, any flat 2D board), wherever it sits in the window.
 *
 * The board's 49 inner grid corners are "X corners": of the four squares
 * meeting there, the two diagonal pairs have the same colour and neighbours
 * differ. Pieces sit in the middle of their squares and seldom cover a
 * corner, so most of the 49 survive pieces, highlights and arrows, and very
 * little else in a window looks like that. The finder scores every pixel as
 * an X corner, keeps the strongest, fits the 7x7 lattice they form, then
 * checks that the squares alternate between two colours.
 */
#pragma once

#include <expected>
#include <string>

#include "vision/image.hpp"

namespace chess::vision {

/**
 * @brief Finds the board's squares in a screenshot.
 * @param image The screenshot.
 * @return The squares' rectangle, or why there is no board.
 */
std::expected<BoardRect, std::string> find_board(const Image& image);

}  // namespace chess::vision
