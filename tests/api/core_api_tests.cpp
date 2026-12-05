// Track 12: the public API of chess_core. Deprecation: the replacement works,
// and the deprecated function still does the same thing (it must, for a whole
// minor release). See docs/api/chess_core.md and docs/api/versioning.md.

#include <gtest/gtest.h>

#include "core/game.hpp"
#include "core/pgn.hpp"
#include "core/position.hpp"

namespace chess {
namespace {

constexpr std::string_view Scholar = R"([Event "Test"]
[Result "1-0"]

1. e4 e5 2. Bc4 Nc6 3. Qh5 Nf6 4. Qxf7# 1-0
)";

TEST(CoreApi, GameFromPgnReplaysTheMainLine) {
    const auto pgn = read_pgn(Scholar);
    ASSERT_TRUE(pgn) << to_string(pgn.error());
    const Game game = game_from_pgn(*pgn);
    EXPECT_EQ(game.moves().size(), 7u);
    EXPECT_EQ(game.result(), (GameResult{Outcome::WhiteWins, EndReason::Checkmate}));
    EXPECT_EQ(game.start_position(), Position::start());
}

TEST(CoreApi, GameFromPgnKeepsTheStartPosition) {
    const auto pgn = read_pgn(R"([FEN "4k3/8/8/8/8/8/4P3/4K3 w - - 0 1"]
[SetUp "1"]

1. e4 *
)");
    ASSERT_TRUE(pgn) << to_string(pgn.error());
    const Game game = game_from_pgn(*pgn);
    EXPECT_EQ(game.start_position().fen(), "4k3/8/8/8/8/8/4P3/4K3 w - - 0 1");
    EXPECT_EQ(game.moves().size(), 1u);
}

TEST(CoreApi, RoundTripThroughPgn) {
    Game game;
    for (const auto* san : {"d4", "d5", "c4", "e6", "Nc3"}) ASSERT_TRUE(game.play_san(san)) << san;
    EXPECT_EQ(game_from_pgn(to_pgn(game)).position(), game.position());
}

// The one place in the project that still calls the deprecated function, on
// purpose: during the deprecation window it must keep its old behaviour.
// Silence the warning for this call only, never for the whole file or build.
TEST(CoreApi, DeprecatedToGameStillWorksDuringTheDeprecationWindow) {
    const auto pgn = read_pgn(Scholar);
    ASSERT_TRUE(pgn);
#if defined(_MSC_VER)
#    pragma warning(push)
#    pragma warning(disable : 4996)  // 'to_game': was declared deprecated
#elif defined(__GNUC__)
#    pragma GCC diagnostic push
#    pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif
    const Game old_way = to_game(*pgn);
#if defined(_MSC_VER)
#    pragma warning(pop)
#elif defined(__GNUC__)
#    pragma GCC diagnostic pop
#endif
    EXPECT_EQ(old_way.moves().size(), 7u);
    EXPECT_EQ(old_way.position(), game_from_pgn(*pgn).position());
}

}  // namespace
}  // namespace chess
