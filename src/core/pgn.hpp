#pragma once
// PGN (Portable Game Notation): reading and writing chess games as text.
//
//   [Event "Casual game"]
//   [White "Alice"]
//   ...
//   [Result "1-0"]
//
//   1. e4 e5 2. Nf3 {a comment} Nc6 $1 3. Bb5 (3. Bc4 Bc5) a6 1-0
//
// Supported: tag pairs (with \" and \\ escapes), SAN movetext, {brace} and
// ;line comments, NAGs ($1, and the !, ?, !!, ??, !?, ?! suffixes), the FEN /
// SetUp tags, several games per file. Variations "( ... )" are read and
// skipped (only the main line is kept).
//
// Track 1: the tokenizer returns a std::variant of token types; the parser
// handles each with std::visit. Errors are values (std::expected), with the
// line number where they happened.

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "core/export.hpp"
#include "core/game.hpp"
#include "core/position.hpp"

namespace chess {

struct PgnTag {
    std::string name;
    std::string value;
    bool operator==(const PgnTag&) const = default;
};

struct PgnMove {
    Move move;
    std::string san;
    std::vector<int> nags;  // numeric annotation glyphs: 1 = "!", 2 = "?", ...
    std::string comment;    // the comment that follows the move ("" if none)
    bool operator==(const PgnMove&) const = default;
};

struct CHESS_CORE_API PgnGame {
    std::vector<PgnTag> tags;  // in file order
    Position start = Position::start();
    std::string intro_comment;  // a comment before the first move
    std::vector<PgnMove> moves;
    std::string result = "*";  // "1-0", "0-1", "1/2-1/2" or "*"

    // The value of a tag, if present. The view points into this game: it is
    // valid as long as the game is alive and its tags aren't changed.
    std::optional<std::string_view> tag(std::string_view name) const;
    // Sets (or adds) a tag.
    void set_tag(std::string_view name, std::string value);
    bool operator==(const PgnGame&) const = default;
};

struct PgnError {
    int line = 0;
    std::string message;
    bool operator==(const PgnError&) const = default;
};
CHESS_CORE_API std::string to_string(const PgnError& e);  // "line 3: illegal move 'Ke9'"

// Reads the first game in `text`.
CHESS_CORE_API std::expected<PgnGame, PgnError> read_pgn(std::string_view text);
// Reads every game in `text`.
CHESS_CORE_API std::expected<std::vector<PgnGame>, PgnError> read_pgn_games(std::string_view text);

// Writes a game in export format: the seven standard tags first, movetext
// wrapped at 80 columns, then the result.
CHESS_CORE_API std::string write_pgn(const PgnGame& game);

// Converting between a playable Game and a PgnGame.
CHESS_CORE_API PgnGame to_pgn(const Game& game, std::vector<PgnTag> tags = {});
// Replays the main line of `game` from its start position.
CHESS_CORE_API Game game_from_pgn(const PgnGame& game);

// Deprecated in 0.3 (track 12): "to_game" did not say what it converts from,
// and reads badly next to to_pgn. Still exported from the shared library, so
// programs linked against an older libchess_core keep running (ABI); calling
// it from new code warns (API). Migration: docs/api/versioning.md.
[[deprecated("use game_from_pgn(pgn) instead; removed in 1.0")]]
CHESS_CORE_API Game to_game(const PgnGame& game);

// ---------------------------------------------------------------------------
// The tokenizer, public so it can be tested on its own.
// ---------------------------------------------------------------------------
namespace pgn {

struct TagToken {
    std::string name;
    std::string value;  // escapes already resolved
};
struct MoveToken {
    std::string_view san;  // without move number or !? suffix
};
struct CommentToken {
    std::string_view text;  // without the braces / leading ';'
};
struct NagToken {
    int value;
};
struct VariationStart {};
struct VariationEnd {};
struct ResultToken {
    std::string_view text;  // "1-0", "0-1", "1/2-1/2" or "*"
};

using Token = std::variant<TagToken, MoveToken, CommentToken, NagToken, VariationStart, VariationEnd, ResultToken>;

struct Lexeme {
    Token token;
    int line;
};

// Splits `text` into tokens. Move numbers ("12." "12...") are dropped. The
// string_views in the result point into `text`: keep it alive while you use them.
CHESS_CORE_API std::expected<std::vector<Lexeme>, PgnError> tokenize(std::string_view text);

}  // namespace pgn
}  // namespace chess
