// Track 1: the PGN reader and writer.

#include <gtest/gtest.h>

#include <random>
#include <string>
#include <variant>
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
    for (const PgnMove& m : g.moves) out.push_back(m.san);
    return out;
}

}  // namespace

TEST(PgnTokenizer, ProducesVariantTokens) {
    const auto tokens = pgn::tokenize(R"([White "A \"quoted\" name"] 1. e4 $1 e5!? {hi} (1... c5) 1-0)");
    ASSERT_TRUE(tokens.has_value()) << to_string(tokens.error());
    std::vector<std::size_t> kinds;
    for (const auto& lexeme : *tokens) kinds.push_back(lexeme.token.index());
    // Tag, Move, Nag, Move, Nag, Comment, VarStart, Move, VarEnd, Result
    EXPECT_EQ(kinds, (std::vector<std::size_t>{0, 1, 3, 1, 3, 2, 4, 1, 5, 6}));
    EXPECT_EQ(std::get<pgn::TagToken>((*tokens)[0].token).value, R"(A "quoted" name)");
    EXPECT_EQ(std::get<pgn::NagToken>((*tokens)[4].token).value, 5);  // "!?"
    EXPECT_EQ(std::get<pgn::ResultToken>(tokens->back().token).text, "1-0");
}

TEST(PgnTokenizer, CountsLinesAndReportsErrors) {
    const auto tokens = pgn::tokenize("1. e4\n; a line comment\n% escaped line\n2. Nf3");
    ASSERT_TRUE(tokens.has_value());
    EXPECT_EQ(tokens->back().line, 4);
    EXPECT_EQ(std::get<pgn::CommentToken>((*tokens)[1].token).text, " a line comment");

    const auto unterminated = pgn::tokenize("1. e4 {never closed\n\n");
    ASSERT_FALSE(unterminated.has_value());
    EXPECT_EQ(unterminated.error().line, 1);
    EXPECT_FALSE(pgn::tokenize("[White \"no end").has_value());
    EXPECT_FALSE(pgn::tokenize("1. e4 @").has_value());
}

TEST(PgnReader, ReadsTheOperaGame) {
    const auto game = read_pgn(Opera);
    ASSERT_TRUE(game.has_value()) << to_string(game.error());
    EXPECT_EQ(game->tag("White"), "Paul Morphy");
    EXPECT_EQ(game->tag("ECO"), "C41");
    EXPECT_FALSE(game->tag("Annotator").has_value());
    EXPECT_EQ(game->result, "1-0");
    ASSERT_EQ(game->moves.size(), 33u);
    EXPECT_EQ(game->moves[0].san, "e4");
    EXPECT_EQ(game->moves.back().san, "Rd8#");
    EXPECT_EQ(game->moves[5].comment, "This is a weak move already.");
    EXPECT_EQ(game->moves[16].comment, "Black is in what's like a zugzwang position here.");  // newline collapsed
    EXPECT_EQ(game->moves[18].nags, std::vector<int>{1});  // 10. Nxb5!

    const Game played = game_from_pgn(*game);
    EXPECT_EQ(played.result().reason, EndReason::Checkmate);
}

TEST(PgnReader, SkipsVariationsAndAcceptsVariousSpellings) {
    const auto game = read_pgn("1.e4 (1.d4 d5 (1...Nf6 2.c4) 2.c4) 1...e5 2.Nf3 Nc6 3.Bb5 a6 4.0-0 *");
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

TEST(PgnReader, SeveralGames) {
    const std::string text = std::string(Opera) + "\n[Event \"Second\"]\n\n1. d4 d5 1/2-1/2\n\n1. c4 *\n";
    const auto games = read_pgn_games(text);
    ASSERT_TRUE(games.has_value()) << to_string(games.error());
    ASSERT_EQ(games->size(), 3u);
    EXPECT_EQ((*games)[1].tag("Event"), "Second");
    EXPECT_EQ((*games)[1].result, "1/2-1/2");
    EXPECT_EQ(sans((*games)[2]), std::vector<std::string>{"c4"});
}

TEST(PgnWriter, ExportFormat) {
    PgnGame game = *read_pgn("1. e4 {best by test} e5 $2 2. Nf3 *");
    game.set_tag("White", "Me");
    game.set_tag("Annotator", "A \"quote\"");
    const std::string text = write_pgn(game);
    constexpr std::string_view expected = R"([Event "?"]
[Site "?"]
[Date "????.??.??"]
[Round "?"]
[White "Me"]
[Black "?"]
[Result "*"]
[Annotator "A \"quote\""]

1. e4 {best by test} 1... e5 $2 2. Nf3 *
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
