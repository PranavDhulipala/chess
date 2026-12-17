/**
 * @file validate.hpp
 * @brief Checks a parsed position for the things the move generator relies on.
 *
 * Castling rooks must be where they should be, an en passant square must be
 * one a pawn really just skipped, and neither side may have more pieces than
 * a game can produce. Used by Position::from_fen.
 */
#pragma once

#include <expected>
#include <string>

#include "core/position.hpp"

namespace chess {

/**
 * @brief Checks piece counts, castling rights and the en passant square.
 *
 * Kings, pawns on the back ranks and the side not to move being in check are
 * checked by Position::from_fen itself, not here.
 *
 * @param pos The position to check.
 * @return Nothing on success, else a message saying why the position can't be played.
 */
std::expected<void, std::string> check_position(const Position& pos);

}  // namespace chess
