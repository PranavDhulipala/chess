// A fuzz target for everything that parses outside text: FEN, moves in UCI
// and SAN notation, and the lines a UCI engine prints.
//
// libFuzzer calls LLVMFuzzerTestOneInput millions of times with mutated
// inputs and watches for crashes, sanitizer reports and timeouts. The target
// must not crash on *any* input, and it checks invariants with CHESS_CHECK
// (which aborts), so a wrong answer is found as well as a crash.
//
// Input format (so the fuzzer can reach deep code quickly):
//   line 1:        a FEN
//   other lines:   moves (UCI "e2e4" or SAN "Nf3") played from that position
//   every line:    also fed to the engine-output parsers (parse_info, parse_bestmove)
//
// The same function is linked into chess_fuzz_replay (fuzz/replay_main.cpp),
// which runs the saved corpus on every platform as an ordinary test.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/check.hpp"
#include "core/game.hpp"
#include "core/notation.hpp"
#include "core/position.hpp"
#include "core/validate.hpp"
#include "engine/uci.hpp"

namespace {

constexpr std::size_t MaxMoves = 64;  // keep each run fast: the fuzzer wants many runs per second

std::vector<std::string_view> lines_of(std::string_view text) {
    std::vector<std::string_view> lines;
    while (!text.empty()) {
        const auto nl = text.find('\n');
        auto line = text.substr(0, nl);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        lines.push_back(line);
        if (nl == std::string_view::npos) break;
        text.remove_prefix(nl + 1);
    }
    return lines;
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    // BEGIN SOLUTION(track3): Feed the input to the FEN, UCI/SAN move and engine-line parsers; CHESS_CHECK their invariants.
    using namespace chess;
    const std::string_view input(reinterpret_cast<const char*>(data), size);
    const auto lines = lines_of(input);

    // 1. Engine output: must never crash; a parsed info line has a sane shape.
    for (const auto line : lines) {
        if (const auto info = parse_info(line)) CHESS_CHECK(info->pv.size() <= line.size(), "pv longer than the line");
        (void)parse_bestmove(line);
    }

    // 2. FEN: what we accept, we can print and read back to the same thing.
    if (lines.empty()) return 0;
    const auto pos = Position::from_fen(lines.front());
    if (!pos) return 0;
    CHESS_CHECK(lines.front().size() <= MaxFenLength, "from_fen accepted a FEN over the length limit");
    const auto again = Position::from_fen(pos->fen());
    CHESS_CHECK(again.has_value(), "fen() produced a FEN that from_fen rejects");
    CHESS_CHECK(again->fen() == pos->fen(), "FEN round trip changed the position");

    // 3. Moves: parse, check the notation round trips, play.
    Game game(*pos);
    for (std::size_t i = 1; i < lines.size() && i <= MaxMoves; ++i) {
        const Position& now = game.position();
        auto move = parse_uci(now, lines[i]);
        if (!move) move = parse_san(now, lines[i]);
        if (!move) continue;
        CHESS_CHECK(parse_uci(now, to_uci(*move)) == move, "UCI round trip");
        CHESS_CHECK(parse_san(now, to_san(now, *move)) == move, "SAN round trip");
        CHESS_CHECK(game.play(*move), "a parsed move was not playable");
        // Every position a legal move reaches must be one we would accept as input.
        const std::string fen = game.position().fen();
        const auto reread = Position::from_fen(fen);
        CHESS_CHECK(reread.has_value() && reread->fen() == fen, "a legal move led to a position from_fen rejects");
    }
    (void)game.result();
    return 0;
    // STUB (void)lines_of(std::string_view(reinterpret_cast<const char*>(data), size));
    // STUB return 0;
    // END SOLUTION
}
