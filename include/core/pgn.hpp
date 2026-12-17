/**
 * @file pgn.hpp
 * @brief PGN (Portable Game Notation): reading and writing chess games as text.
 *
 *     [Event "Casual game"]
 *     [White "Alice"]
 *     ...
 *     [Result "1-0"]
 *
 *     1. e4 e5 2. Nf3 {a comment} Nc6 $1 3. Bb5 (3. Bc4 Bc5) a6 1-0
 *
 * The reader takes the first game of a text: its tag pairs (quotes and
 * backslashes escaped with a backslash; a FEN tag sets the start position)
 * and the main line in SAN. Comments, annotations ($1, !?), variations and
 * move numbers are skipped. The writer produces export format: the seven
 * standard tags first, then the movetext wrapped at 80 columns.
 */
#pragma once

#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/game.hpp"
#include "core/position.hpp"

namespace chess {

/** @brief One tag pair, e.g. [White "Alice"]; `value` is unescaped. */
struct PgnTag {
    std::string name;
    std::string value;
    bool operator==(const PgnTag&) const = default;
};

/** @brief One game as PGN describes it: tags, start position, main line and result. */
struct PgnGame {
    std::vector<PgnTag> tags;  // in file order
    Position start = Position::start();
    std::vector<Move> moves;   // the main line, each legal in turn from `start`
    std::string result = "*";  // "1-0", "0-1", "1/2-1/2" or "*"

    /**
     * @brief Looks up a tag by name (case-sensitive).
     * @param name The tag name, e.g. "White".
     * @return The first matching value, or nullopt. The view points into
     *         `tags`, so it dangles once the game changes or is destroyed.
     */
    std::optional<std::string_view> tag(std::string_view name) const;
};

/** @brief Why a PGN text could not be read. */
struct PgnError {
    int line = 0;  // 1-based line of the text where reading stopped
    std::string message;
};
/**
 * @brief Formats an error for display.
 * @param e The error.
 * @return E.g. "line 3: illegal or ambiguous move 'Ke9'".
 */
std::string to_string(const PgnError& e);

/**
 * @brief Reads the first game in a PGN text.
 * @param text The PGN text; anything after the first game is ignored.
 * @return The game, or the first problem found. If the movetext has no
 *         result token, the Result tag (when valid) supplies the result.
 */
std::expected<PgnGame, PgnError> read_pgn(std::string_view text);

/**
 * @brief Writes a game in PGN export format.
 *
 * The Seven Tag Roster comes first ("?" for missing tags; Result always comes
 * from `game.result`), then SetUp and FEN if the game does not start from the
 * initial position, then the remaining tags in order.
 *
 * @param game The game.
 * @return The PGN text, ending with a newline.
 */
std::string write_pgn(const PgnGame& game);

/**
 * @brief Converts a playable Game into a PgnGame.
 * @param game The game.
 * @param tags The tags to attach.
 * @return The PgnGame; its result is taken from Game::result().
 */
PgnGame to_pgn(const Game& game, std::vector<PgnTag> tags = {});
/**
 * @brief Replays a PgnGame as a playable Game.
 * @param game The PGN game.
 * @return The Game from `game.start` with `game.moves` played in order; a
 *         move that is not legal at its turn is skipped without an error.
 */
Game game_from_pgn(const PgnGame& game);

}  // namespace chess
