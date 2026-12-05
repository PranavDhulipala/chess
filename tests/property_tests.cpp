// Track 3: property-based tests. Instead of "this input gives that output",
// state what must hold for *every* position, then check it on thousands of
// positions from random legal games.
//
// Each game is generated from a seed, and the seed is printed on failure
// (SCOPED_TRACE), so any failure can be replayed exactly. More games:
//   CHESSCPP_PROPERTY_GAMES=500 ctest --preset local -R Property

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <random>
#include <string>

#include <gtest/gtest.h>

#include "core/game.hpp"
#include "core/notation.hpp"
#include "core/position.hpp"
#include "core/validate.hpp"

namespace {

using namespace chess;

constexpr int MaxPlies = 200;

int count_kings(const Position& pos, Color c) {
    int n = 0;
    for (Square s = 0; s < 64; ++s) n += pos.at(s) == Piece{PieceType::King, c} ? 1 : 0;
    return n;
}

// Checks every invariant at one position. Uses EXPECT_ so one run reports
// all broken properties, not just the first.
void check_invariants(const Position& pos) {
    // 1. FEN round trip: printing and reading back gives the same position.
    const auto again = Position::from_fen(pos.fen());
    ASSERT_TRUE(again) << pos.fen() << ": " << again.error();
    EXPECT_EQ(again->fen(), pos.fen());
    EXPECT_TRUE(again->same_position(pos));

    // 2. Everything the move generator produces, the validator accepts.
    EXPECT_TRUE(check_position(pos)) << pos.fen();

    const auto moves = pos.legal_moves();
    for (const Move& m : moves) {
        // 3. Notation round trips: UCI and SAN name exactly this move.
        EXPECT_EQ(parse_uci(pos, to_uci(m)), m) << pos.fen() << " " << to_uci(m);
        EXPECT_EQ(parse_san(pos, to_san(pos, m)), m) << pos.fen() << " " << to_san(pos, m);

        // 4. A legal move keeps one king each, passes the turn, and never
        //    leaves the mover's king attacked.
        const Position next = pos.after(m);
        EXPECT_EQ(count_kings(next, Color::White), 1);
        EXPECT_EQ(count_kings(next, Color::Black), 1);
        EXPECT_EQ(next.side_to_move(), ~pos.side_to_move());
        EXPECT_FALSE(next.is_attacked(next.king_square(pos.side_to_move()), next.side_to_move()))
            << pos.fen() << " " << to_uci(m);
    }

    // 5. No legal moves means the game is over: mate if in check, else stalemate.
    Game g(pos);
    if (moves.empty()) {
        EXPECT_NE(g.result().outcome, Outcome::Ongoing) << pos.fen();
    }
}

// Parameterized by seed: Games/RandomGame.KeepsInvariants/7 is game number 7.
class RandomGame : public ::testing::TestWithParam<int> {};

TEST_P(RandomGame, KeepsInvariants) {
    const auto seed = static_cast<std::uint64_t>(GetParam());
    SCOPED_TRACE("seed " + std::to_string(seed));
    // std::mt19937_64 gives the same numbers everywhere. The std
    // distributions do *not* (each standard library implements them its own
    // way), so we reduce with % ourselves: a tiny bias, but reproducible.
    std::mt19937_64 rng(seed);

    Game game;
    std::vector<std::string> fens{game.position().fen()};
    for (int ply = 0; ply < MaxPlies && game.result().outcome == Outcome::Ongoing; ++ply) {
        check_invariants(game.position());
        if (HasFatalFailure()) return;
        const auto moves = game.position().legal_moves();
        ASSERT_FALSE(moves.empty());
        ASSERT_TRUE(game.play(moves[static_cast<std::size_t>(rng() % moves.size())]));
        fens.push_back(game.position().fen());
    }
    check_invariants(game.position());

    // 6. Undo walks back through exactly the positions we went through.
    while (game.undo()) {
        fens.pop_back();
        ASSERT_EQ(game.position().fen(), fens.back());
    }
    EXPECT_EQ(fens.size(), 1u);
}

int games_to_play() {
    if (const char* env = std::getenv("CHESSCPP_PROPERTY_GAMES")) return std::max(1, std::atoi(env));
    return 25;
}

INSTANTIATE_TEST_SUITE_P(Games, RandomGame, ::testing::Range(1, 1 + games_to_play()));

}  // namespace
