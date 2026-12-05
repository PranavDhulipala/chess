#pragma once
// Parsing the text a UCI engine prints. Pure functions, no I/O: easy to test.
//
//   info depth 18 seldepth 25 multipv 1 score cp 34 nodes 1234 pv e2e4 e7e5 g1f3
//   info depth 30 score mate -3 pv h7h6 d8h4
//   bestmove e2e4 ponder e7e5
//   bestmove (none)                      <- no legal moves (mate or stalemate)

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace chess {

// An engine score, always from the point of view of the side to move.
struct Score {
    enum class Kind { Centipawns, Mate };
    Kind kind = Kind::Centipawns;
    int value = 0;  // centipawns, or moves to mate (negative: getting mated; 0: already mated)

    static constexpr Score cp(int v) { return {Kind::Centipawns, v}; }
    static constexpr Score mate(int moves) { return {Kind::Mate, moves}; }
    constexpr bool is_mate() const { return kind == Kind::Mate; }
    constexpr Score flipped() const { return {kind, -value}; }  // the other side's view
    constexpr bool operator==(const Score&) const = default;
};

std::string to_string(const Score& s);  // "+0.34", "-1.20", "#3", "#-2"

struct InfoLine {
    int depth = 0;
    int multipv = 1;               // 1 = best line, 2 = second best, ...
    Score score;
    std::vector<std::string> pv;   // the principal variation, in UCI notation
};

// Limits on what we accept from an engine (track 11: engine output is
// untrusted input). Lines over the limits are rejected or cut.
inline constexpr int MaxMultiPv = 256;
inline constexpr std::size_t MaxPvLength = 256;

// Returns std::nullopt for info lines without a score (e.g. "info currmove e2e4"),
// and for lines outside the limits above (multipv not in 1..MaxMultiPv, negative
// depth). A pv longer than MaxPvLength is cut to it.
std::optional<InfoLine> parse_info(std::string_view line);

struct BestMove {
    std::string move;    // empty for "(none)"
    std::string ponder;  // may be empty
};
std::optional<BestMove> parse_bestmove(std::string_view line);

// Splits on spaces (any number of them).
std::vector<std::string_view> split_words(std::string_view line);

}  // namespace chess
