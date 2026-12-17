/**
 * @file perft_suite_tests.cpp
 * @brief A fixture and a parameterized test over the published perft table.
 *
 * One TEST_P, many instances: each position becomes its own named test
 * ("PerftSuite.Counts/kiwipete"), so a failure names the position, and
 * `ctest -R kiwipete` runs just that one.
 *
 * Positions and counts: https://www.chessprogramming.org/Perft_Results
 */

#include <cstdint>
#include <cstdlib>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "core/notation.hpp"
#include "core/perft.hpp"
#include "core/position.hpp"

namespace {

using namespace chess;

struct PerftCase {
    std::string_view name;
    std::string_view fen;
    std::vector<std::uint64_t> nodes;  // nodes[d - 1] = perft(d)
};

// So a failing parameter prints as its name, not as a byte dump.
void PrintTo(const PerftCase& c, std::ostream* os) { *os << c.name; }

const std::vector<PerftCase>& perft_table() {
    static const std::vector<PerftCase> table{
        {"startpos", StartFen, {20, 400, 8'902, 197'281, 4'865'609}},
        {"kiwipete",
         "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
         {48, 2'039, 97'862, 4'085'603}},
        {"endgame", "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1", {14, 191, 2'812, 43'238, 674'624}},
        {"promotions", "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1", {6, 264, 9'467, 422'333}},
        {"promotions_mirrored",
         "r2q1rk1/pP1p2pp/Q4n2/bbp1p3/Np6/1B3NBn/pPPP1PPP/R3K2R b KQ - 0 1",
         {6, 264, 9'467, 422'333}},
        {"talkchess", "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8", {44, 1'486, 62'379, 2'103'487}},
        {"middlegame",
         "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10",
         {46, 2'079, 89'890, 3'894'594}},
    };
    return table;
}

// A fixture: shared setup for every test in the suite. Here it decides how
// much work a run may do, so the suite is quick by default (also in Debug
// and under sanitizers) and thorough when asked:  CHESS_PERFT_NODES=0
// (no limit) or any other node budget.
class PerftSuite : public ::testing::TestWithParam<PerftCase> {
protected:
    void SetUp() override {
        if (const char* env = std::getenv("CHESS_PERFT_NODES")) budget_ = std::strtoull(env, nullptr, 10);
        auto pos = Position::from_fen(GetParam().fen);
        ASSERT_TRUE(pos) << pos.error();
        position_ = *pos;
    }

    bool within_budget(std::uint64_t nodes) const { return budget_ == 0 || nodes <= budget_; }

    Position position_;

private:
    std::uint64_t budget_ = 200'000;
};

TEST_P(PerftSuite, Counts) {
    const PerftCase& c = GetParam();
    int checked = 0;
    for (std::size_t d = 1; d <= c.nodes.size(); ++d) {
        if (!within_budget(c.nodes[d - 1])) break;
        EXPECT_EQ(perft(position_, static_cast<int>(d)), c.nodes[d - 1]) << c.name << " at depth " << d;
        ++checked;
    }
    EXPECT_GE(checked, 2) << "the budget is too small to test anything";
}

TEST_P(PerftSuite, DivideAddsUp) {
    // perft_divide must agree with perft, and list each legal move once.
    const auto divide = perft_divide(position_, 2);
    std::uint64_t total = 0;
    for (const auto& [move, nodes] : divide) total += nodes;
    EXPECT_EQ(total, GetParam().nodes[1]);
    EXPECT_EQ(divide.size(), GetParam().nodes[0]);
}

TEST_P(PerftSuite, FenRoundTrips) { EXPECT_EQ(position_.fen(), GetParam().fen); }

INSTANTIATE_TEST_SUITE_P(Published, PerftSuite, ::testing::ValuesIn(perft_table()),
                         [](const ::testing::TestParamInfo<PerftCase>& info) { return std::string(info.param.name); });

}  // namespace
