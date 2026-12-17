/**
 * @file pgn_tests.cpp
 * @brief The PGN reader and writer.
 */

#include <gtest/gtest.h>

#include <random>
#include <string>
#include <vector>

#include "core/game.hpp"
#include "core/notation.hpp"
#include "core/pgn.hpp"

namespace {

using namespace chess;

constexpr std::string_view Opera = R"([Event "Paris"]
[Site "Paris FRA"]
[Date "1858.??.??"]
[Round "?"]
[White "Paul Morphy"]
[Black "Duke Karl / Count Isouard"]
[Result "1-0"]
[ECO "C41"]

1. e4 e5 2. Nf3 d6 3. d4 Bg4 {This is a weak move already.} 4. dxe5 Bxf3
5. Qxf3 dxe5 6. Bc4 Nf6 7. Qb3 Qe7 8. Nc3 c6 9. Bg5 {Black is in what's like a
zugzwang position here.} b5 10. Nxb5! cxb5 11. Bxb5+ Nbd7 12. O-O-O Rd8
13. Rxd7 Rxd7 14. Rd1 Qe6 15. Bxd7+ Nxd7 16. Qb8+ Nxb8 17. Rd8# 1-0
)";

std::vector<std::string> sans(const PgnGame& g) {
    std::vector<std::string> out;
    Position pos = g.start;
    for (const Move& m : g.moves) {
        out.push_back(to_san(pos, m));
        pos.make_move(m);
    }
    return out;
}

}  // namespace

TEST(PgnReader, ReadsTheOperaGame) {
    const auto game = read_pgn(Opera);
    ASSERT_TRUE(game.has_value()) << to_string(game.error());
    EXPECT_EQ(game->tag("White"), "Paul Morphy");
    EXPECT_EQ(game->tag("ECO"), "C41");
    EXPECT_FALSE(game->tag("Annotator").has_value());
    EXPECT_EQ(game->result, "1-0");
    ASSERT_EQ(game->moves.size(), 33u);  // comments and the ! of 10. Nxb5! skipped
    EXPECT_EQ(sans(*game).front(), "e4");
    EXPECT_EQ(sans(*game).back(), "Rd8#");

    const Game played = game_from_pgn(*game);
    EXPECT_EQ(played.result().reason, EndReason::Checkmate);
}

TEST(PgnReader, SkipsVariationsAndAcceptsVariousSpellings) {
    const auto game = read_pgn("1.e4 (1.d4 d5 (1...Nf6 2.c4) 2.c4) 1...e5 $1 2.Nf3 !? Nc6 ; to the end of the line\n"
                               "3.Bb5 a6?! 4.0-0 *");
    ASSERT_TRUE(game.has_value()) << to_string(game.error());
    EXPECT_EQ(sans(*game), (std::vector<std::string>{"e4", "e5", "Nf3", "Nc6", "Bb5", "a6", "O-O"}));
    EXPECT_EQ(game->result, "*");
}

TEST(PgnReader, FenTagSetsTheStartPosition) {
    const auto game = read_pgn(R"([SetUp "1"]
[FEN "4k3/8/8/8/8/8/4P3/4K3 b - - 0 40"]

40... Kd7 41. e4 *)");
    ASSERT_TRUE(game.has_value()) << to_string(game.error());
    EXPECT_EQ(game->start.fullmove_number(), 40);
    EXPECT_EQ(sans(*game), (std::vector<std::string>{"Kd7", "e4"}));
}

TEST(PgnReader, ErrorsCarryLineNumbers) {
    const auto illegal = read_pgn("[Event \"x\"]\n\n1. e4 e5\n2. Ke3 *");
    ASSERT_FALSE(illegal.has_value());
    EXPECT_EQ(illegal.error().line, 4);
    EXPECT_EQ(to_string(illegal.error()), "line 4: illegal or ambiguous move 'Ke3'");

    EXPECT_FALSE(read_pgn("1. e4 (1. d4 *").has_value());       // result inside a variation
    EXPECT_FALSE(read_pgn("1. e4 e5 ) *").has_value());          // unmatched ')'
    EXPECT_FALSE(read_pgn("[FEN \"not a fen\"] *").has_value());  // bad FEN
    EXPECT_FALSE(read_pgn("").has_value());                     // no game
}

TEST(PgnReader, TakesTheFirstGame) {
    const std::string text = std::string(Opera) + "\n[Event \"Second\"]\n\n1. d4 d5 1/2-1/2\n";
    const auto game = read_pgn(text);
    ASSERT_TRUE(game.has_value()) << to_string(game.error());
    EXPECT_EQ(game->tag("Event"), "Paris");
    EXPECT_EQ(game->moves.size(), 33u);
    EXPECT_EQ(read_pgn("[Result \"0-1\"]\n\n1. f3 e5 2. g4 Qh4#")->result, "0-1");  // no result after the moves
}

TEST(PgnWriter, ExportFormat) {
    PgnGame game = *read_pgn("1. e4 {best by test} e5 $2 2. Nf3 *");
    game.tags = {{"White", "Me"}, {"Annotator", "A \"quote\""}};
    const std::string text = write_pgn(game);
    constexpr std::string_view expected = R"([Event "?"]
[Site "?"]
[Date "????.??.??"]
[Round "?"]
[White "Me"]
[Black "?"]
[Result "*"]
[Annotator "A \"quote\""]

1. e4 e5 2. Nf3 *
)";
    EXPECT_EQ(text, expected);
}

TEST(PgnWriter, WrapsLongMovetext) {
    const std::string text = write_pgn(*read_pgn(Opera));
    std::size_t start = 0;
    while (start < text.size()) {
        const std::size_t end = text.find('\n', start);
        EXPECT_LE(end - start, 80u) << text.substr(start, end - start);
        start = end + 1;
    }
}

TEST(PgnRoundTrip, WriteReadWriteIsStable) {
    for (const std::string_view source : {Opera, std::string_view(R"([FEN "4k3/8/8/8/8/8/4P3/4K3 b - - 0 40"]
40... Kd7 {only move?} 41. e4 $14 1/2-1/2)")}) {
        const auto first = read_pgn(source);
        ASSERT_TRUE(first.has_value()) << to_string(first.error());
        const std::string written = write_pgn(*first);
        const auto second = read_pgn(written);
        ASSERT_TRUE(second.has_value()) << to_string(second.error()) << '\n' << written;
        EXPECT_EQ(second->moves, first->moves);
        EXPECT_EQ(second->start, first->start);
        EXPECT_EQ(second->result, first->result);
        EXPECT_EQ(write_pgn(*second), written);
    }
}

TEST(PgnRoundTrip, RandomGames) {
    std::mt19937 rng(2024);
    for (int g = 0; g < 30; ++g) {
        Game game;
        for (int ply = 0; ply < 120 && game.result().outcome == Outcome::Ongoing; ++ply) {
            const auto moves = game.position().legal_moves();
            game.play(moves[std::uniform_int_distribution<std::size_t>(0, moves.size() - 1)(rng)]);
        }
        const PgnGame pgn = to_pgn(game, {{"Event", "random"}});
        const auto back = read_pgn(write_pgn(pgn));
        ASSERT_TRUE(back.has_value()) << to_string(back.error()) << '\n' << write_pgn(pgn);
        EXPECT_EQ(back->moves, pgn.moves);
        EXPECT_EQ(back->result, pgn.result);
        EXPECT_EQ(game_from_pgn(*back).position(), game.position());
    }
}
