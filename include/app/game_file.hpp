/**
 * @file game_file.hpp
 * @brief Saving and opening games as PGN text (Game > Save game…, Open game…).
 *
 * No Qt: the window reads and writes the file; these functions turn text
 * into a game and back.
 */
#pragma once

#include <expected>
#include <string>
#include <string_view>

#include "app/game_controller.hpp"
#include "core/game.hpp"

namespace chess {

/**
 * @brief The PGN result token of an outcome.
 * @param o The outcome.
 * @return "1-0", "0-1", "1/2-1/2", or "*" for a game still going.
 */
std::string_view result_string(Outcome o);

/**
 * @brief The controller's game as PGN.
 *
 * Tags: Event, Site, today's Date, White, Black, and the result, including
 * a resignation or a flag fall the board doesn't know about. A game that
 * didn't start from the initial position also gets the SetUp and FEN tags.
 * @param game The controller holding the game.
 * @param white The White player's name.
 * @param black The Black player's name.
 * @return The PGN text.
 */
std::string save_pgn(const GameController& game, const std::string& white, const std::string& black);

/** @brief A game read from PGN. */
struct OpenedGame {
    Game game;
    std::string white;                   // "?" if the tag is missing
    std::string black;                   // "?" if the tag is missing
    Outcome outcome = Outcome::Ongoing;  // from the Result tag
};

/**
 * @brief Reads the first game in a PGN text.
 * @param text The PGN text.
 * @return The game, or an error message if the text is not a valid PGN game.
 */
std::expected<OpenedGame, std::string> open_pgn(std::string_view text);

}  // namespace chess
