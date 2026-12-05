// Track 3: robustness. Malformed and hostile input is rejected with a reason
// (never a crash), limits are enforced at their edges, and preconditions
// that stay on in Release really abort (death tests).

#include <string>
#include <string_view>

#include <gtest/gtest.h>

#include "core/check.hpp"
#include "core/notation.hpp"
#include "core/perft.hpp"
#include "core/position.hpp"
#include "core/validate.hpp"
#include "engine/uci.hpp"

namespace {

using namespace chess;

// A fixture with helpers shared by the FEN tests.
class FenInput : public ::testing::Test {
protected:
    // Rejected, and the message mentions `why` (so users learn what to fix).
    static void expect_rejected(std::string_view fen, std::string_view why) {
        const auto pos = Position::from_fen(fen);
        ASSERT_FALSE(pos) << "accepted: " << fen;
        EXPECT_NE(pos.error().find(why), std::string::npos) << "message: " << pos.error();
    }
    static void expect_accepted(std::string_view fen) {
        const auto pos = Position::from_fen(fen);
        EXPECT_TRUE(pos) << fen << ": " << (pos ? "" : pos.error());
    }
};

TEST_F(FenInput, LengthLimitIsEnforcedAtTheEdge) {
    // A valid FEN padded with spaces to exactly the limit is fine; one more byte is not.
    std::string fen(StartFen);
    fen.resize(MaxFenLength, ' ');
    expect_accepted(fen);
    fen.push_back(' ');
    expect_rejected(fen, "limit");
    expect_rejected(std::string(100'000, 'p'), "limit");  // and the parser never sees it
}

TEST_F(FenInput, RejectsControlAndNonAsciiBytes) {
    expect_rejected(std::string(StartFen) + '\0', "control");
    expect_rejected("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBN\x7f w KQkq - 0 1", "control");
    expect_rejected("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1 \xc3\xa9", "non-ASCII");
}

TEST_F(FenInput, AcceptsCommonWhitespace) {
    expect_accepted("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1\n");
    expect_accepted("  rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR\tw KQkq - 0 1\r\n");
    expect_accepted("4k3/8/8/8/8/8/8/4K3 w");  // the counters and more are optional
}

TEST_F(FenInput, FieldCount) {
    expect_rejected("", "fields");
    expect_rejected("4k3/8/8/8/8/8/8/4K3", "fields");
    expect_rejected("4k3/8/8/8/8/8/8/4K3 w - - 0 1 extra", "fields");
}

TEST_F(FenInput, MoveCounters) {
    expect_accepted("4k3/8/8/8/8/8/8/4K3 w - - 999999 999999");
    expect_rejected("4k3/8/8/8/8/8/8/4K3 w - - 1000000 1", "digits");  // would overflow on a long game
    expect_rejected("4k3/8/8/8/8/8/8/4K3 w - - -1 1", "non-negative");
    expect_rejected("4k3/8/8/8/8/8/8/4K3 w - - 0 1e9", "non-negative");
    expect_rejected("4k3/8/8/8/8/8/8/4K3 w - - 0 x", "non-negative");
}

TEST_F(FenInput, PieceCounts) {
    expect_rejected("4k3/8/8/8/8/P7/PPPPPPPP/4K3 w - - 0 1", "pawns");         // 9 white pawns
    expect_rejected("4k3/8/8/8/8/QQQQQQQQ/QQQQQQQQ/4K3 b - - 0 1", "pieces");  // 17 white pieces
    expect_accepted("4k3/8/8/8/8/QQQQQQQQ/QQQQQQQ1/4K3 b - - 0 1");            // 16 is possible
}

TEST_F(FenInput, CastlingRightsNeedKingAndRookAtHome) {
    expect_accepted("r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1");
    expect_rejected("r3k2r/8/8/8/8/8/8/R3K3 w K - 0 1", "castling right 'K'");    // no h1 rook
    expect_rejected("r3k2r/8/8/8/8/8/8/1R2K2R w Q - 0 1", "castling right 'Q'");  // rook on b1
    expect_rejected("r3k2r/8/8/8/8/8/8/R2K3R w KQ - 0 1", "castling right");      // king on d1
    expect_rejected("r4k1r/8/8/8/8/8/8/R3K2R w k - 0 1", "castling right 'k'");
}

TEST_F(FenInput, EnPassantSquareMustFollowADoublePush) {
    // After 1. e4: Black to move, e3 is the square the pawn skipped.
    expect_accepted("rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq e3 0 1");
    // Wrong rank for the side to move.
    expect_rejected("rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR w KQkq e3 0 1", "en passant");
    // No pawn that could have made the double push.
    expect_rejected("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR b KQkq e3 0 1", "en passant");
    // Regression (found by fuzzing, fuzz/corpus/regressions/ep-captures-own-king):
    // White to move with an en passant square on rank 3. Before validation the
    // pawn on d2 could "capture en passant" on e3 and remove the piece on e2:
    // its own king. is_attacked(NoSquare) is false, so the move even counted
    // as legal, and the game went on without a white king. The fuzz target's
    // "every reached position round-trips through FEN" invariant caught it.
    expect_rejected("4k3/8/8/8/8/8/3PK3/8 w - e3 0 1", "en passant");
}

TEST_F(FenInput, PublishedPositionsStillParse) {
    for (const std::string_view fen : {
             StartFen,
             std::string_view("r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1"),
             std::string_view("rnbqkbnr/ppp1p1pp/8/3pPp2/8/8/PPPP1PPP/RNBQKBNR w KQkq f6 0 3"),
             std::string_view("rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8"),
         })
        expect_accepted(fen);
}

TEST(MoveInput, GarbageIsNotAMove) {
    const Position start = Position::start();
    for (const std::string_view text : {"", "e2", "e2e9", "e2e4e5e6", "z9z9", "e7e8q", "0000", "\xff\xfe"})
        EXPECT_FALSE(parse_uci(start, text)) << text;
    EXPECT_FALSE(parse_uci(start, std::string(1'000'000, 'e')));
    for (const std::string_view text : {"", "N", "Nf", "Nf9", "Ke2", "O-O", "e5", "xx", "Qxf7#"})
        EXPECT_FALSE(parse_san(start, text)) << text;
}

TEST(EngineInput, MalformedEngineLinesAreIgnored) {
    EXPECT_FALSE(parse_info("info score cp"));                 // missing value
    EXPECT_FALSE(parse_info("info score cp 99999999999999"));  // does not fit an int
    EXPECT_FALSE(parse_info("info score lowerbound"));         // unknown kind
    EXPECT_FALSE(parse_info(std::string(100'000, ' ')));
    EXPECT_FALSE(parse_bestmove("bestmove"));
    EXPECT_FALSE(parse_bestmove(""));
    const auto info = parse_info("info depth 99999999999 score cp 12");  // bad depth: ignored, line kept
    ASSERT_TRUE(info);
    EXPECT_EQ(info->depth, 0);
}

// Death tests: the statement must make the process die, and its stderr must
// match the regex. GoogleTest runs it in a child process. The "threadsafe"
// style re-runs the test binary for the child instead of fork()ing, which
// is safe even when other threads exist (and is the only style on Windows).
// By convention death test suites are named *DeathTest and run first.
class ChecksDeathTest : public ::testing::Test {
protected:
    void SetUp() override { GTEST_FLAG_SET(death_test_style, "threadsafe"); }
};

TEST_F(ChecksDeathTest, FailedCheckPrintsAndAborts) {
    EXPECT_DEATH(CHESS_CHECK(1 + 1 == 3, "arithmetic is broken"), "check failed.*arithmetic is broken");
}

TEST_F(ChecksDeathTest, PerftDivideNeedsAPositiveDepth) {
    EXPECT_DEATH(perft_divide(Position::start(), 0), "perft_divide needs depth");
}

TEST_F(ChecksDeathTest, PassingCheckDoesNothing) {
    CHESS_CHECK(1 + 1 == 2, "never printed");
    SUCCEED();
}

}  // namespace
