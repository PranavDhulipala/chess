// Unit tests for chess_core. A deliberately tiny test harness (no framework)
// so there is nothing to download; swap in GoogleTest/Catch2 later if you like.

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "core/game.hpp"
#include "core/notation.hpp"
#include "core/perft.hpp"
#include "core/position.hpp"

namespace {

int g_failures = 0;

#define CHECK(expr)                                                                         \
    do {                                                                                    \
        if (!(expr)) {                                                                      \
            ++g_failures;                                                                   \
            std::cerr << std::format("  {}({}): CHECK failed: {}\n", __FILE__, __LINE__, #expr); \
        }                                                                                   \
    } while (false)

#define CHECK_EQ(a, b)                                                                          \
    do {                                                                                        \
        const auto& va_ = (a);                                                                  \
        const auto& vb_ = (b);                                                                  \
        if (!(va_ == vb_)) {                                                                    \
            ++g_failures;                                                                       \
            std::cerr << std::format("  {}({}): CHECK_EQ failed: {} == {}\n    left:  {}\n    right: {}\n", \
                                     __FILE__, __LINE__, #a, #b, va_, vb_);                     \
        }                                                                                       \
    } while (false)

using namespace chess;

Position fen(std::string_view f) {
    auto p = Position::from_fen(f);
    if (!p) {
        std::cerr << std::format("  bad test FEN '{}': {}\n", f, p.error());
        ++g_failures;
        return Position::start();
    }
    return *p;
}

std::string san_of(std::string_view position_fen, std::string_view uci) {
    const Position p = fen(position_fen);
    const auto m = parse_uci(p, uci);
    return m ? to_san(p, *m) : std::format("<illegal {}>", uci);
}

// ---------------------------------------------------------------------------

void test_fen_round_trip() {
    for (std::string_view f : {
             StartFen,
             std::string_view("r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1"),
             std::string_view("rnbqkbnr/ppp1p1pp/8/3pPp2/8/8/PPPP1PPP/RNBQKBNR w KQkq f6 0 3"),
             std::string_view("8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1"),
         }) {
        CHECK_EQ(fen(f).fen(), std::string(f));
    }
}

void test_fen_errors() {
    CHECK(!Position::from_fen("8/8/8/8/8/8/8/8 w - - 0 1"));                      // no kings
    CHECK(!Position::from_fen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP w KQkq - 0 1"));  // 7 ranks
    CHECK(!Position::from_fen("rnbqkbnr/ppppxppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"));  // bad letter
    CHECK(!Position::from_fen("4k3/8/8/8/8/8/8/4K2R x - - 0 1"));                 // bad side
    CHECK(!Position::from_fen("4k3/4R3/8/8/8/8/8/4K3 w - - 0 1"));                // side not to move in check
    CHECK(!Position::from_fen("4k3/8/8/8/8/8/8/P3K3 w - - 0 1"));                 // pawn on rank 1
    const auto err = Position::from_fen("4k3/8/8/8/8/8/8/8 w - - 0 1");
    CHECK(!err && err.error() == "each side needs exactly one king");
}

void test_perft() {
    struct Case {
        std::string_view name;
        std::string_view fen;
        std::vector<std::uint64_t> expected;  // expected[d-1] = perft(d)
    };
    // Reference numbers: https://www.chessprogramming.org/Perft_Results
    const std::vector<Case> cases = {
        {"start", StartFen, {20, 400, 8'902, 197'281, 4'865'609}},
        {"kiwipete", "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1", {48, 2'039, 97'862, 4'085'603}},
        {"position 3", "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1", {14, 191, 2'812, 43'238, 674'624}},
        {"position 4", "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1", {6, 264, 9'467, 422'333}},
        {"position 5", "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8", {44, 1'486, 62'379, 2'103'487}},
        {"position 6", "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10", {46, 2'079, 89'890, 3'894'594}},
    };
#ifdef NDEBUG
    constexpr std::size_t max_depth = 5;
#else
    constexpr std::size_t max_depth = 3;  // debug builds are much slower
#endif
    for (const auto& c : cases) {
        const Position p = fen(c.fen);
        for (std::size_t d = 1; d <= std::min(max_depth, c.expected.size()); ++d) {
            const auto nodes = perft(p, static_cast<int>(d));
            if (nodes != c.expected[d - 1]) {
                ++g_failures;
                std::cerr << std::format("  perft {} depth {}: got {}, expected {}\n", c.name, d, nodes,
                                         c.expected[d - 1]);
            }
        }
    }
}

void test_san() {
    CHECK_EQ(san_of(StartFen, "e2e4"), "e4");
    CHECK_EQ(san_of(StartFen, "g1f3"), "Nf3");
    CHECK_EQ(san_of("4k3/8/8/8/8/8/8/1N2KN2 w - - 0 1", "b1d2"), "Nbd2");  // file disambiguation
    CHECK_EQ(san_of("4k3/8/8/R7/8/8/8/R3K3 w - - 0 1", "a1a3"), "R1a3");   // rank disambiguation
    CHECK_EQ(san_of("r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1", "e1g1"), "O-O");
    CHECK_EQ(san_of("r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1", "e1c1"), "O-O-O");
    CHECK_EQ(san_of("4k3/1P6/8/8/8/8/8/4K3 w - - 0 1", "b7b8q"), "b8=Q+");
    CHECK_EQ(san_of("rnbqkbnr/ppp2ppp/4p3/3pP3/8/8/PPPP1PPP/RNBQKBNR w KQkq d6 0 3", "e5d6"), "exd6");
    CHECK_EQ(san_of("6k1/5ppp/8/8/8/8/5PPP/3R2K1 w - - 0 1", "d1d8"), "Rd8#");
    CHECK_EQ(san_of("r1bqkb1r/pppp1ppp/2n2n2/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR w KQkq - 4 4", "h5f7"), "Qxf7#");
}

void test_scholars_mate() {
    Game g;
    for (std::string_view m : {"e4", "e5", "Bc4", "Nc6", "Qh5", "Nf6", "Qxf7#"}) CHECK(g.play_san(m));
    CHECK_EQ(to_string(g.result()), "1-0 (checkmate)");
    CHECK(g.undo());
    CHECK(g.result().outcome == Outcome::Ongoing);
    CHECK(!g.play_san("Qxf8"));  // illegal: changes nothing
    CHECK_EQ(g.moves().size(), std::size_t{6});
}

void test_draws() {
    CHECK_EQ(to_string(Game(fen("7k/5Q2/6K1/8/8/8/8/8 b - - 0 1")).result()), "1/2-1/2 (stalemate)");
    CHECK_EQ(to_string(Game(fen("4k3/8/8/8/8/8/8/4KB2 w - - 0 1")).result()), "1/2-1/2 (insufficient material)");
    CHECK(Game(fen("4k3/8/8/8/8/8/8/3NKN2 w - - 0 1")).result().outcome == Outcome::Ongoing);  // two knights
    CHECK_EQ(to_string(Game(fen("4k3/8/8/8/8/8/4P3/4K3 w - - 100 80")).result()), "1/2-1/2 (50-move rule)");

    Game g;
    for (int i = 0; i < 2; ++i)
        for (std::string_view m : {"Nf3", "Nf6", "Ng1", "Ng8"}) CHECK(g.play_san(m));
    CHECK_EQ(to_string(g.result()), "1/2-1/2 (threefold repetition)");
}

void test_castling_rights() {
    Game g(fen("r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1"));
    CHECK(g.play_uci("h1h2"));  // white king-side rook moves: lose K
    CHECK_EQ(g.position().fen(), std::string("r3k2r/8/8/8/8/8/7R/R3K3 b Qkq - 1 1"));
    CHECK(g.play_uci("a8a1"));  // black rook captures on a1: black loses q, white loses Q
    CHECK_EQ(g.position().fen(), std::string("4k2r/8/8/8/8/8/7R/r3K3 w k - 0 2"));
}

void test_en_passant_square_only_when_capturable() {
    Game g;
    CHECK(g.play_san("e4"));  // no black pawn next to e4: no en passant square recorded
    CHECK(g.position().en_passant_square() == NoSquare);
}

}  // namespace

int main() {
    struct Test {
        std::string_view name;
        void (*fn)();
    };
    const Test tests[] = {
        {"fen round trip", test_fen_round_trip},
        {"fen errors", test_fen_errors},
        {"perft", test_perft},
        {"san", test_san},
        {"scholar's mate", test_scholars_mate},
        {"draws", test_draws},
        {"castling rights", test_castling_rights},
        {"en passant square", test_en_passant_square_only_when_capturable},
    };
    for (const auto& t : tests) {
        const int before = g_failures;
        const auto t0 = std::chrono::steady_clock::now();
        t.fn();
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0);
        std::cout << std::format("[{}] {} ({} ms)\n", g_failures == before ? "PASS" : "FAIL", t.name, ms.count());
    }
    std::cout << (g_failures ? std::format("{} check(s) failed\n", g_failures) : "All tests passed\n");
    return g_failures ? 1 : 0;
}
