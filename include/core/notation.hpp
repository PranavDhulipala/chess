/**
 * @file notation.hpp
 * @brief Converting moves to and from text, and drawing a board as text.
 *
 * - UCI notation: "e2e4", "e7e8q" (what engines such as Stockfish speak).
 * - SAN notation: "e4", "Nf3", "exd6", "O-O", "e8=Q+", "Qxf7#" (what people write).
 */
#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/position.hpp"

namespace chess {

/**
 * @brief Writes a move in UCI notation.
 * @param m The move.
 * @return From and to squares, plus a lowercase promotion letter ("e7e8q").
 */
std::string to_uci(const Move& m);
/**
 * @brief Writes moves in UCI notation, as engines' "searchmoves" take them.
 * @param moves The moves.
 * @return One UCI string per move.
 */
std::vector<std::string> to_uci(std::span<const Move> moves);
/**
 * @brief Parses a move in UCI notation ("e2e4", "e7e8q"); case-insensitive.
 * @param pos The position the move is played in.
 * @param uci The move text.
 * @return The legal move, or nullopt if the text is malformed or illegal.
 */
std::optional<Move> parse_uci(const Position& pos, std::string_view uci);

/**
 * @brief Writes a move in SAN, with the minimal disambiguation and a '+' or '#' suffix.
 * @param pos The position *before* the move.
 * @param m A legal move in `pos`.
 * @return The SAN text, e.g. "Nbd7", "exd6", "O-O", "e8=Q+".
 */
std::string to_san(const Position& pos, const Move& m);
/**
 * @brief Parses a move in SAN.
 *
 * The check, mate and annotation suffix is optional and ignored ("Nf3",
 * "Nf3+", "e4!?"), and "0-0" is accepted for "O-O".
 *
 * @param pos The position the move is played in.
 * @param san The move text.
 * @return The legal move, or nullopt if the text is malformed, ambiguous or illegal.
 */
std::optional<Move> parse_san(const Position& pos, std::string_view san);

/**
 * @brief Draws the board as text, White at the bottom, with file and rank labels.
 * @param pos The position.
 * @return A multi-line string; pieces use the FEN letters, '.' marks an empty square.
 */
std::string ascii_board(const Position& pos);

}  // namespace chess
