// Track 11 tests: input validation at the chess_analyzerd protocol boundary
// (Linux only, like the daemon). The protocol's normal behaviour is tested
// in daemon_tests.cpp (track 6).

#include <string>

#include <gtest/gtest.h>

#include "daemon/protocol.hpp"

using namespace chess::daemon;

namespace {
const std::string Start = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
}

TEST(ProtocolLimits, RejectsControlAndNonAsciiBytes) {
    EXPECT_TRUE(parse_request("ping"));
    EXPECT_TRUE(parse_request("\tping\t"));  // tabs are fine
    EXPECT_FALSE(parse_request(std::string("pi\0ng", 5)));
    EXPECT_FALSE(parse_request("eval \x1b[31m" + Start));
    EXPECT_FALSE(parse_request("eval " + Start + "\xc3\xa9"));
    const auto r = parse_request(std::string("book \x7f", 6));
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().find("control or non-ASCII"), std::string::npos);
}

TEST(ProtocolLimits, BoundsTheFenField) {
    const std::string long_fen = Start + " " + std::string(MaxFenLength, '1');
    for (const std::string verb : {"book ", "eval ", "analyze ", "annotate e2e4 "}) {
        const auto r = parse_request(verb + long_fen);
        ASSERT_FALSE(r) << verb;
        EXPECT_TRUE(r.error().starts_with("invalid FEN: longer than")) << r.error();
    }
    const auto odd = parse_request("eval " + Start + " ;rm -rf");
    ASSERT_FALSE(odd);
    EXPECT_TRUE(odd.error().starts_with("invalid FEN")) << odd.error();
    EXPECT_TRUE(parse_request("analyze " + Start));
}

TEST(ProtocolLimits, MovesMustLookLikeUci) {
    EXPECT_TRUE(parse_request("annotate e7e8q " + Start));
    EXPECT_FALSE(parse_request("annotate e2e44 " + Start));
    EXPECT_FALSE(parse_request("annotate i2i4 " + Start));
    EXPECT_FALSE(parse_request("annotate e2e9 " + Start));
    EXPECT_FALSE(parse_request("annotate e7e8k " + Start));
    EXPECT_FALSE(parse_request("annotate " + std::string(4000, 'a') + " " + Start));
}

TEST(ProtocolLimits, NumericOptionsCannotOverflow) {
    EXPECT_FALSE(parse_request("analyze movetime=99999999999999999999 " + Start));
    EXPECT_FALSE(parse_request("analyze multipv=2147483648 " + Start));
    EXPECT_FALSE(parse_request("analyze movetime=60001 " + Start));
    EXPECT_TRUE(parse_request("analyze movetime=60000 multipv=10 " + Start));
}

TEST(ProtocolLimits, LineBufferNeverServesAnOverlongLine) {
    LineBuffer b(16);
    b.append(std::string(17, 'x'));
    EXPECT_TRUE(b.overflowed());
    EXPECT_FALSE(b.next_line());
}
