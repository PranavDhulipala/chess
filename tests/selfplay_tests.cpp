// Track 10D: self-play data generation.
#include <gtest/gtest.h>

#include "search/evaluator.hpp"
#include "selfplay/selfplay.hpp"

using namespace chess;
using namespace chess::selfplay;

TEST(SelfplayRecord, EncodeDecodeKeepsPlacementAndSideToMove) {
    const auto pos = *Position::from_fen("r1bqk2r/pppp1ppp/2n2n2/2b1p3/2B1P3/5N2/PPPP1PPP/RNBQ1RK1 b kq - 5 4");
    const Record r = encode(pos, -42);
    EXPECT_EQ(r.score, -42);
    EXPECT_EQ(r.stm, 1);
    const Position back = decode(r);
    for (Square s = 0; s < 64; ++s) EXPECT_EQ(back.at(s), pos.at(s)) << square_name(s);
    EXPECT_EQ(back.side_to_move(), Color::Black);
}

TEST(SelfplayRecord, SquaresPackTwoPerByte) {
    const Record r = encode(Position::start(), 0);
    EXPECT_EQ(r.board[0], 4 | (2 << 4));   // a1 rook, b1 knight
    EXPECT_EQ(r.board[31] & 15, 8 | 2);    // g8: black knight
    EXPECT_EQ(r.board[31] >> 4, 8 | 4);    // h8: black rook
    EXPECT_EQ(r.board[12], 0);             // a4..b4 empty
}

namespace {
Settings quick() {
    Settings s;
    s.nodes = 300;
    s.max_plies = 120;
    return s;
}
}  // namespace

TEST(Selfplay, GameRecordsQuietPositionsWithConsistentResults) {
    search::PestoEvaluator eval;
    std::mt19937_64 rng(7);
    const auto records = play_game(eval, quick(), rng);
    ASSERT_FALSE(records.empty());
    for (const Record& r : records) {
        EXPECT_LE(r.result, 2);
        EXPECT_FALSE(decode(r).in_check());
        EXPECT_LE(std::abs(r.score), quick().score_limit);
    }
    // One result per game: a record's result flips with its side to move.
    const auto white_result = [](const Record& r) { return r.stm == 0 ? r.result : 2 - r.result; };
    for (const Record& r : records) EXPECT_EQ(white_result(r), white_result(records.front()));
}

TEST(Selfplay, SameSeedSameGame) {
    search::PestoEvaluator eval;
    std::mt19937_64 a(3), b(3);
    const auto ra = play_game(eval, quick(), a);
    const auto rb = play_game(eval, quick(), b);
    ASSERT_EQ(ra.size(), rb.size());
    for (std::size_t i = 0; i < ra.size(); ++i) EXPECT_EQ(ra[i].board, rb[i].board);
}

TEST(Selfplay, RunDropsDuplicatesAcrossGames) {
    search::PestoEvaluator eval;
    Settings s = quick();
    s.random_plies = 0;  // every game the same: all but the first game are duplicates
    std::size_t written = 0;
    const auto stats = run(eval, s, 3, 2, 1, [&](const std::vector<Record>& r) { written += r.size(); });
    EXPECT_EQ(stats.games, 3u);
    EXPECT_EQ(stats.positions, written);
    EXPECT_GE(stats.duplicates, 2 * stats.positions);  // fixed nodes, one search thread: the games are identical
}
