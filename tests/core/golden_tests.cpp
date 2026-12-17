/**
 * @file golden_tests.cpp
 * @brief Golden-file tests: perft-divide listings, board drawings, a game record.
 *
 * Good for output that is long, exact and reviewed by eye once. A change to
 * the output shows up as a readable diff of tests/core/golden/.
 */

#include <algorithm>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "core/game.hpp"
#include "core/notation.hpp"
#include "core/perft.hpp"
#include "core/position.hpp"
#include "golden.hpp"

namespace {

using namespace chess;
using chess::test::matches_golden;

// Same format as Stockfish's "go perft": compare
// them line by line to find a move generator bug.
std::string divide_text(std::string_view fen, int depth) {
    const auto pos = Position::from_fen(fen);
    if (!pos) return "invalid FEN: " + pos.error();
    // Sorted by move text: the golden file pins the counts, not the order in
    // which the move generator happens to produce moves (it has changed before).
    std::vector<std::pair<std::string, std::uint64_t>> lines;
    for (const auto& [move, nodes] : perft_divide(*pos, depth)) lines.emplace_back(to_uci(move), nodes);
    std::ranges::sort(lines);
    std::string out;
    std::uint64_t total = 0;
    for (const auto& [uci, nodes] : lines) {
        out += std::format("{}: {}\n", uci, nodes);
        total += nodes;
    }
    out += std::format("\nNodes searched: {}\n", total);
    return out;
}

// Movetext in SAN with move numbers, the body of a PGN file.
std::string movetext(const Game& game) {
    std::string out;
    const auto moves = game.moves();
    const auto positions = game.positions();
    for (std::size_t i = 0; i < moves.size(); ++i) {
        if (i % 2 == 0)
            out += std::format("{}{}. ", i == 0 ? "" : " ", i / 2 + 1);
        else
            out += ' ';
        out += to_san(positions[i], moves[i]);
    }
    out += std::format(" {}\n", to_string(game.result()));
    return out;
}

TEST(Golden, PerftDivideKiwipete) {
    EXPECT_TRUE(matches_golden("perft_divide_kiwipete_d2.txt",
                               divide_text("r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1", 2)));
}

TEST(Golden, PerftDivideStartDepth3) {
    EXPECT_TRUE(matches_golden("perft_divide_start_d3.txt", divide_text(StartFen, 3)));
}

TEST(Golden, AsciiBoardAfterItalianOpening) {
    Game game;
    for (const auto* uci : {"e2e4", "e7e5", "g1f3", "b8c6", "f1c4", "f8c5"}) ASSERT_TRUE(game.play_uci(uci)) << uci;
    EXPECT_TRUE(matches_golden("board_italian.txt", ascii_board(game.position()) + game.position().fen() + "\n"));
}

TEST(Golden, OperaGameMovetext) {
    // Morphy vs Duke Karl / Count Isouard, Paris 1858: checks, captures,
    // castling queenside, a promotion-free but sharp game ending in mate.
    Game game;
    for (const auto* san : {"e4",    "e5",  "Nf3",  "d6",   "d4",  "Bg4", "dxe5",  "Bxf3", "Qxf3", "dxe5",  "Bc4",
                            "Nf6",   "Qb3", "Qe7",  "Nc3",  "c6",  "Bg5", "b5",    "Nxb5", "cxb5", "Bxb5+", "Nbd7",
                            "O-O-O", "Rd8", "Rxd7", "Rxd7", "Rd1", "Qe6", "Bxd7+", "Nxd7", "Qb8+", "Nxb8",  "Rd8#"})
        ASSERT_TRUE(game.play_san(san)) << san;
    EXPECT_TRUE(matches_golden("opera_game.txt", movetext(game)));
}

}  // namespace
