/**
 * @file uci.hpp
 * @brief Parsing the text a UCI engine prints: pure functions, no I/O, so
 *        they are easy to test.
 *
 * The lines handled look like this:
 *
 *     info depth 18 seldepth 25 multipv 1 score cp 34 nodes 1234 pv e2e4 e7e5 g1f3
 *     info depth 30 score mate -3 pv h7h6 d8h4
 *     bestmove e2e4 ponder e7e5
 *     bestmove (none)                      <- no legal moves (mate or stalemate)
 */
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace chess {

/** @brief An engine score, always from the point of view of the side to move. */
struct Score {
    /** @brief Whether `value` is centipawns or moves to mate. */
    enum class Kind { Centipawns, Mate };
    Kind kind = Kind::Centipawns;
    int value = 0;  // centipawns, or moves to mate (negative: getting mated; 0: already mated)

    /**
     * @brief A centipawn score.
     * @param v Centipawns; positive is good for the side to move.
     * @return The score.
     */
    static constexpr Score cp(int v) { return {Kind::Centipawns, v}; }

    /**
     * @brief A mate score.
     * @param moves Full moves to mate; negative if the side to move gets mated,
     *        0 if it is already mated.
     * @return The score.
     */
    static constexpr Score mate(int moves) { return {Kind::Mate, moves}; }

    /** @brief Whether this is a mate score. */
    constexpr bool is_mate() const { return kind == Kind::Mate; }

    /** @brief The same score from the other side's point of view. */
    constexpr Score flipped() const { return {kind, -value}; }

    constexpr bool operator==(const Score&) const = default;
};

/**
 * @brief Formats a score for display.
 * @param s The score.
 * @return Pawns with a sign and two decimals ("+0.34", "-1.20"), or "#3" / "#-2"
 *         for mates.
 */
std::string to_string(const Score& s);

/** @brief One scored line from an "info" message. */
struct InfoLine {
    int depth = 0;
    int multipv = 1;               // 1 = best line, 2 = second best, ...
    Score score;
    std::vector<std::string> pv;   // the principal variation, in UCI notation
};

/**
 * @brief Parses an "info" line.
 * @param line One line of engine output.
 * @return The line's depth, multipv, score and pv; nullopt if it is not an
 *         info line or has no score (for example "info currmove e2e4").
 */
std::optional<InfoLine> parse_info(std::string_view line);

/**
 * @brief Parses a "bestmove" line.
 * @param line One line of engine output.
 * @return The move in UCI notation, an empty string for "bestmove (none)",
 *         or nullopt if the line is not a bestmove line.
 */
std::optional<std::string> parse_bestmove(std::string_view line);

}  // namespace chess
