/**
 * @file board_text.hpp
 * @brief A position in words, for a language model.
 *
 * Small models misread FEN, so the board goes in as a diagram and as piece
 * lists, together with the legal moves.
 */
#pragma once

#include <string>

#include "core/position.hpp"

namespace chess::llm {

/**
 * @brief Describes a position for a model playing one side.
 *
 * The text holds "You play White. It is White's turn.", a board diagram,
 * both sides' pieces by square, the castling rights, and the side to move's
 * legal moves in SAN.
 * @param pos The position to describe.
 * @param side The side the model plays.
 * @return Multi-line plain text.
 */
std::string board_text(const Position& pos, Color side);

}  // namespace chess::llm
