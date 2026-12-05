// Track 13: variant rules in chess_core.
//
// Perft numbers come from published suites (cited per test). If our move
// generator agrees with them, castling with rooks anywhere, explosions,
// drops and the variant game ends all follow the same rules as those
// programs.

#include <gtest/gtest.h>

#include <cstdint>
#include <set>
#include <string>
#include <string_view>

#include "core/game.hpp"
#include "core/movelist.hpp"
#include "core/notation.hpp"
#include "core/perft.hpp"
#include "core/position.hpp"

namespace {

using namespace chess;

Position load(std::string_view fen, Variant v) {
    auto pos = Position::from_fen(fen, v);
    EXPECT_TRUE(pos.has_value()) << fen << ": " << (pos ? "" : pos.error());
    return pos ? *pos : Position::start();
}

Move uci(const Position& pos, std::string_view text) {
    const auto m = parse_uci(pos, text);
    EXPECT_TRUE(m.has_value()) << text << " in " << pos.fen();
    return m.value_or(Move{});
}

struct PerftCase {
    const char* name;
    Variant variant;
    const char* fen;
    int depth;
    std::uint64_t nodes;
};

void PrintTo(const PerftCase& c, std::ostream* os) { *os << c.name << " d" << c.depth; }

class VariantPerft : public ::testing::TestWithParam<PerftCase> {};

TEST_P(VariantPerft, MatchesPublishedCount) {
    const PerftCase& c = GetParam();
    const Position pos = load(c.fen, c.variant);
    EXPECT_EQ(perft(pos, c.depth), c.nodes) << c.fen;
}

// Chess960: python-chess, examples/perft/chess960.perft (ids 0-7), the
// standard Chess960 perft suite (from Reinhard Scharnagl's list).
INSTANTIATE_TEST_SUITE_P(
    Chess960, VariantPerft,
    ::testing::Values(
        PerftCase{"start518", Variant::Chess960, "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", 4, 197281},
        PerftCase{"id0", Variant::Chess960, "bqnb1rkr/pp3ppp/3ppn2/2p5/5P2/P2P4/NPP1P1PP/BQ1BNRKR w HFhf - 0 1", 3, 12189},
        PerftCase{"id1", Variant::Chess960, "2nnrbkr/p1qppppp/8/1ppb4/6PP/3PP3/PPP2P2/BQNNRBKR w HEhe - 0 1", 3, 18002},
        PerftCase{"id2", Variant::Chess960, "b1q1rrkb/pppppppp/3nn3/8/P7/1PPP4/4PPPP/BQNNRKRB w GE - 0 1", 3, 10471},
        PerftCase{"id3", Variant::Chess960, "qbbnnrkr/2pp2pp/p7/1p2pp2/8/P3PP2/1PPP1KPP/QBBNNR1R w hf - 0 1", 3, 13440},
        PerftCase{"id4", Variant::Chess960, "1nbbnrkr/p1p1ppp1/3p4/1p3P1p/3Pq2P/8/PPP1P1P1/QNBBNRKR w HFhf - 0 1", 3, 31058},
        PerftCase{"id5", Variant::Chess960, "qnbnr1kr/ppp1b1pp/4p3/3p1p2/8/2NPP3/PPP1BPPP/QNB1R1KR w HEhe - 0 1", 4, 824055},
        PerftCase{"id6", Variant::Chess960, "q1bnrkr1/ppppp2p/2n2p2/4b1p1/2NP4/8/PPP1PPPP/QNB1RRKB w ge - 0 1", 4, 732757},
        PerftCase{"id7", Variant::Chess960, "qbn1brkr/ppp1p1p1/2n4p/3p1p2/P7/6PP/QPPPPP2/1BNNBRKR w HFhf - 0 1", 4, 465806}),
    [](const auto& info) { return std::string(info.param.name); });

// Three-check: python-chess, examples/perft/3check.perft ("1+1" = checks
// remaining), and Fairy-Stockfish tests/perft.sh (both FEN styles).
INSTANTIATE_TEST_SUITE_P(
    ThreeCheck, VariantPerft,
    ::testing::Values(
        PerftCase{"kiwipete", Variant::ThreeCheck, "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 1+1", 3, 97848},
        PerftCase{"castling", Variant::ThreeCheck, "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 1+1", 3, 13410},
        PerftCase{"fairy_remaining", Variant::ThreeCheck, "7r/1p4p1/pk3p2/RN6/8/P5Pp/3p1P1P/4R1K1 w - - 1+3 1 39", 3, 12407},
        PerftCase{"fairy_given", Variant::ThreeCheck, "7r/1p4p1/pk3p2/RN6/8/P5Pp/3p1P1P/4R1K1 w - - 1 39 +2+0", 3, 12407}),
    [](const auto& info) { return std::string(info.param.name); });

// Atomic: python-chess, examples/perft/atomic.perft, and Fairy-Stockfish tests/perft.sh.
INSTANTIATE_TEST_SUITE_P(
    Atomic, VariantPerft,
    ::testing::Values(
        PerftCase{"start", Variant::Atomic, "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", 4, 197326},
        PerftCase{"programfox1", Variant::Atomic, "rn2kb1r/1pp1p2p/p2q1pp1/3P4/2P3b1/4PN2/PP3PPP/R2QKB1R b KQkq - 0 1", 3, 45237},
        PerftCase{"programfox2", Variant::Atomic, "rn1qkb1r/p5pp/2p5/3p4/N3P3/5P2/PPP4P/R1BQK3 w Qkq - 0 1", 3, 23353},
        PerftCase{"fairy", Variant::Atomic, "r4b1r/2kb1N2/p2Bpnp1/8/2Pp3p/1P1PPP2/P5PP/R3K2R b KQ - 0 1", 2, 148}),
    [](const auto& info) { return std::string(info.param.name); });

// Crazyhouse: python-chess, examples/perft/crazyhouse.perft, and Fairy-Stockfish tests/perft.sh.
INSTANTIATE_TEST_SUITE_P(
    Crazyhouse, VariantPerft,
    ::testing::Values(
        PerftCase{"start", Variant::Crazyhouse, "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR[] w KQkq - 0 1", 4, 197281},
        PerftCase{"all_drop_types", Variant::Crazyhouse, "2k5/8/8/8/8/8/8/4K3[QRBNPqrbnp] w - - 0 1", 2, 75353},
        PerftCase{"drops", Variant::Crazyhouse, "2k5/8/8/8/8/8/8/4K3[Qn] w - - 0 1", 3, 88634},
        PerftCase{"drops_9th_rank", Variant::Crazyhouse, "2k5/8/8/8/8/8/8/4K3/Qn w - - 0 1", 3, 88634},
        PerftCase{"middlegame", Variant::Crazyhouse, "r1bqk2r/pppp1ppp/2n1p3/4P3/1b1Pn3/2NB1N2/PPP2PPP/R1BQK2R[] b KQkq - 0 1", 3, 58057},
        PerftCase{"promoted", Variant::Crazyhouse, "4k3/1Q~6/8/8/4b3/8/Kpp5/8/ b - - 0 1", 4, 132758},
        PerftCase{"midgame", Variant::Crazyhouse, "2rn1b1r/1pp2n1p/B1PBk1pP/5p1P/P5p1/2P2RP1/RP1QNP2/1NBK4[QPp] w - - 0 1", 2, 3932}),
    [](const auto& info) { return std::string(info.param.name); });

// King of the Hill: Fairy-Stockfish tests/perft.sh. From the start no king
// can reach the centre within 4 plies, so the standard count holds.
INSTANTIATE_TEST_SUITE_P(
    KingOfTheHill, VariantPerft,
    ::testing::Values(
        PerftCase{"start", Variant::KingOfTheHill, "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", 4, 197281},
        PerftCase{"fairy", Variant::KingOfTheHill, "rnb2b1r/ppp2ppp/3k4/8/1PKp1pn1/3Pq3/PBP1P2P/RN1Q1B1R w - - 4 12", 3, 19003}),
    [](const auto& info) { return std::string(info.param.name); });

// ---------------------------------------------------------------------------
// The hash stays right through every variant's make/unmake.
// ---------------------------------------------------------------------------

void walk_and_check_hash(Position& pos, int depth) {
    ASSERT_EQ(pos.hash(), pos.compute_hash()) << pos.fen();
    if (depth == 0) return;
    MoveList moves;
    pos.generate(moves);
    for (const Move& m : moves) {
        const Position before = pos;
        const UndoInfo undo = pos.do_move(m);
        walk_and_check_hash(pos, depth - 1);
        pos.undo_move(m, undo);
        ASSERT_EQ(pos, before) << "undo of " << to_uci(m) << " in " << before.fen();
    }
}

TEST(VariantHash, IncrementalHashAndUndoMatchEverywhere) {
    const std::pair<Variant, const char*> cases[] = {
        {Variant::Chess960, "bqnb1rkr/pp3ppp/3ppn2/2p5/5P2/P2P4/NPP1P1PP/BQ1BNRKR w HFhf - 0 1"},
        {Variant::ThreeCheck, "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1 +1+1"},
        {Variant::Atomic, "rn2kb1r/1pp1p2p/p2q1pp1/3P4/2P3b1/4PN2/PP3PPP/R2QKB1R b KQkq - 0 1"},
        {Variant::Crazyhouse, "4k3/1Q~6/8/8/4b3/8/Kpp5/8[Pp] b - - 0 1"},
        {Variant::KingOfTheHill, "rnb2b1r/ppp2ppp/3k4/8/1PKp1pn1/3Pq3/PBP1P2P/RN1Q1B1R w - - 4 12"},
    };
    for (const auto& [variant, fen] : cases) {
        Position pos = load(fen, variant);
        walk_and_check_hash(pos, 2);
    }
}

TEST(VariantHash, VariantStateIsPartOfTheKey) {
    const Position standard = Position::start();
    EXPECT_NE(Position::start(Variant::Crazyhouse).hash(), standard.hash());
    const Position a = load("4k3/8/8/8/8/8/8/4K3[N] w - - 0 1", Variant::Crazyhouse);
    const Position b = load("4k3/8/8/8/8/8/8/4K3[B] w - - 0 1", Variant::Crazyhouse);
    EXPECT_NE(a.hash(), b.hash());
    const Position c = load("4k3/8/8/8/8/8/8/4K3 w - - 0 1 +1+0", Variant::ThreeCheck);
    const Position d = load("4k3/8/8/8/8/8/8/4K3 w - - 0 1 +2+0", Variant::ThreeCheck);
    EXPECT_NE(c.hash(), d.hash());
    EXPECT_FALSE(c.same_position(d));
}

// ---------------------------------------------------------------------------
// FEN
// ---------------------------------------------------------------------------

TEST(VariantFen, RoundTrips) {
    const std::pair<Variant, const char*> cases[] = {
        {Variant::Chess960, "bqnb1rkr/pp3ppp/3ppn2/2p5/5P2/P2P4/NPP1P1PP/BQ1BNRKR w KQkq - 0 1"},
        {Variant::ThreeCheck, "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1 +1+2"},
        {Variant::Crazyhouse, "4k3/1Q~6/8/8/4b3/8/Kpp5/8[QNPnp] b - - 0 1"},
        {Variant::Atomic, "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"},
        {Variant::KingOfTheHill, "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"},
    };
    for (const auto& [variant, fen] : cases) EXPECT_EQ(load(fen, variant).fen(), fen);
}

TEST(VariantFen, Chess960CastlingNotations) {
    // Shredder-FEN in, X-FEN out (the outermost rooks: "KQkq") and Shredder on request.
    const Position pos = load("bqnb1rkr/pp3ppp/3ppn2/2p5/5P2/P2P4/NPP1P1PP/BQ1BNRKR w HFhf - 0 1", Variant::Chess960);
    EXPECT_EQ(pos.castling_rook(WhiteKingSide), *parse_square("h1"));
    EXPECT_EQ(pos.castling_rook(WhiteQueenSide), *parse_square("f1"));
    EXPECT_EQ(pos.fen(CastlingNotation::Shredder), "bqnb1rkr/pp3ppp/3ppn2/2p5/5P2/P2P4/NPP1P1PP/BQ1BNRKR w HFhf - 0 1");
    EXPECT_EQ(pos.fen(), "bqnb1rkr/pp3ppp/3ppn2/2p5/5P2/P2P4/NPP1P1PP/BQ1BNRKR w KQkq - 0 1");
    // An inner rook needs its file in X-FEN: here the king-side right uses the f-rook, not h.
    const Position inner = load("4k3/8/8/8/8/8/8/R3KR1R w F - 0 1", Variant::Chess960);
    EXPECT_EQ(inner.castling_rook(WhiteKingSide), *parse_square("f1"));
    EXPECT_EQ(inner.fen(), "4k3/8/8/8/8/8/8/R3KR1R w F - 0 1");
}

TEST(VariantFen, RejectsBadVariantFields) {
    EXPECT_FALSE(Position::from_fen("4k3/8/8/8/8/8/8/4K3[K] w - - 0 1", Variant::Crazyhouse));
    EXPECT_FALSE(Position::from_fen("4k3/8/8/8/8/8/8/4K3[Q w - - 0 1", Variant::Crazyhouse));
    EXPECT_FALSE(Position::from_fen("4k3/8/8/8/8/8/8/4K~3 w - - 0 1", Variant::Crazyhouse));
    EXPECT_FALSE(Position::from_fen("4k3/8/8/8/8/8/8/4K3 w C - 0 1", Variant::Chess960));  // no rook on c1
    EXPECT_FALSE(Position::from_fen("4k3/8/8/8/8/8/8/4K3 w - - 0 1 +4+0", Variant::ThreeCheck));
    // Standard FEN rules still hold: the standard parser rejects the pocket.
    EXPECT_FALSE(Position::from_fen("4k3/8/8/8/8/8/8/4K3[Q] w - - 0 1"));
}

TEST(VariantFen, Chess960StartPositions) {
    EXPECT_EQ(Position::chess960_start(518).fen(), Position::start().fen());
    EXPECT_EQ(Position::chess960_start(0).fen(), "bbqnnrkr/pppppppp/8/8/8/8/PPPPPPPP/BBQNNRKR w KQkq - 0 1");
    EXPECT_EQ(Position::chess960_start(959).fen(), "rkrnnqbb/pppppppp/8/8/8/8/PPPPPPPP/RKRNNQBB w KQkq - 0 1");
    // All 960 are different, legal, and have both castling rights for both sides.
    std::set<std::string> seen;
    for (int i = 0; i < 960; ++i) {
        const Position pos = Position::chess960_start(i);
        seen.insert(pos.fen());
        EXPECT_EQ(pos.castling_rights(), WhiteKingSide | WhiteQueenSide | BlackKingSide | BlackQueenSide) << i;
        EXPECT_FALSE(pos.legal_moves().empty()) << i;
    }
    EXPECT_EQ(seen.size(), 960u);
}

TEST(VariantNames, ParseAndPrint) {
    for (const Variant v : AllVariants) {
        EXPECT_EQ(parse_variant(variant_id(v)), v);
        EXPECT_EQ(parse_variant(variant_name(v)), v);
    }
    EXPECT_EQ(parse_variant("koth"), Variant::KingOfTheHill);
    EXPECT_FALSE(parse_variant("bughouse"));
}

// ---------------------------------------------------------------------------
// Chess960 castling
// ---------------------------------------------------------------------------

TEST(Chess960, CastlingIsKingTakesRookAndSpeaksBothUciConventions) {
    // King b1, rooks a1 and h1: queen side the king moves right (b1 -> c1).
    const Position pos = load("1k6/8/8/8/8/8/8/RK5R w KQ - 0 1", Variant::Chess960);
    const Move qs = uci(pos, "b1a1");  // king takes its own rook
    EXPECT_EQ(qs.flag, MoveFlag::CastleQueen);
    EXPECT_EQ(to_uci(pos, qs, true), "b1a1");
    EXPECT_EQ(to_uci(pos, qs, false), "b1c1");
    const Position after = pos.after(qs);
    EXPECT_EQ(after.at(*parse_square("c1")), (Piece{PieceType::King, Color::White}));
    EXPECT_EQ(after.at(*parse_square("d1")), (Piece{PieceType::Rook, Color::White}));
    EXPECT_TRUE(after.at(*parse_square("a1")).empty());
    EXPECT_EQ(after.castling_rights(), NoCastling);

    const Move ks = uci(pos, "b1g1");  // the two-square convention is accepted too
    EXPECT_EQ(ks.flag, MoveFlag::CastleKing);
    EXPECT_EQ(to_uci(ks), "b1h1");
}

TEST(Chess960, KingThatDoesNotMoveAndRookOnTheKingsTarget) {
    // King g1, rook h1: castling leaves the king on g1 and puts the rook on f1.
    const Position pos = load("6k1/8/8/8/8/8/8/6KR w K - 0 1", Variant::Chess960);
    const Position after = pos.after(uci(pos, "g1h1"));
    EXPECT_EQ(after.at(*parse_square("g1")).type, PieceType::King);
    EXPECT_EQ(after.at(*parse_square("f1")).type, PieceType::Rook);
    // King f1, rook g1: they swap places.
    const Position swap = load("k7/8/8/8/8/8/8/5KR1 w K - 0 1", Variant::Chess960);
    const Position swapped = swap.after(uci(swap, "f1g1"));
    EXPECT_EQ(swapped.at(*parse_square("g1")).type, PieceType::King);
    EXPECT_EQ(swapped.at(*parse_square("f1")).type, PieceType::Rook);
}

TEST(Chess960, NoCastlingThroughAttackedSquaresOrPieces) {
    // A black rook on e8 covers e1, which the king (b1 -> g1) would cross.
    const Position attacked = load("1k2r3/8/8/8/8/8/8/1K5R w K - 0 1", Variant::Chess960);
    EXPECT_FALSE(parse_uci(attacked, "b1h1"));
    // A knight on d1 stands in the king's way.
    const Position blocked = load("1k6/8/8/8/8/8/8/1K1N3R w K - 0 1", Variant::Chess960);
    EXPECT_FALSE(parse_uci(blocked, "b1h1"));
    // The castling rook shields the king on the rank: king c1 stays on c1 and the
    // b1 rook goes to d1, which would open the a1 queen's line to the king.
    const Position shield = load("7k/8/8/8/8/8/8/qRK5 w Q - 0 1", Variant::Chess960);
    EXPECT_FALSE(parse_uci(shield, "c1b1"));  // after O-O-O the king on c1 would face the queen on a1
}

// ---------------------------------------------------------------------------
// The other variants
// ---------------------------------------------------------------------------

TEST(KingOfTheHill, KingOnTheHillWins) {
    Game game(load("4k3/8/8/8/8/4K3/8/8 w - - 0 1", Variant::KingOfTheHill));
    EXPECT_EQ(game.result().outcome, Outcome::Ongoing);
    ASSERT_TRUE(game.play_uci("e3e4"));
    const GameResult r = game.result();
    EXPECT_EQ(r.outcome, Outcome::WhiteWins);
    EXPECT_EQ(r.variant, VariantEnd::KingOfTheHill);
    EXPECT_EQ(to_string(r), "1-0 (king of the hill)");
    EXPECT_TRUE(game.position().legal_moves().empty());
    // Bare kings are no draw: they can still walk to the centre.
    EXPECT_FALSE(load("4k3/8/8/8/8/8/8/4K3 w - - 0 1", Variant::KingOfTheHill).insufficient_material());
}

TEST(ThreeCheck, CountsChecksInMakeAndUnmake) {
    Position pos = load("4k3/8/8/8/8/8/8/R3K3 w - - 0 1 +2+0", Variant::ThreeCheck);
    const Move check = uci(pos, "a1a8");
    const UndoInfo undo = pos.do_move(check);
    EXPECT_EQ(pos.checks_given(Color::White), 3);
    EXPECT_EQ(game_result(pos).variant, VariantEnd::ThreeChecks);
    EXPECT_EQ(game_result(pos).outcome, Outcome::WhiteWins);
    pos.undo_move(check, undo);
    EXPECT_EQ(pos.checks_given(Color::White), 2);
    EXPECT_EQ(game_result(pos).outcome, Outcome::Ongoing);
    EXPECT_EQ(pos.after(uci(pos, "a1a7")).checks_given(Color::White), 2);  // not a check
}

TEST(Atomic, CaptureExplodesNeighboursButNotPawns) {
    // Nxd5 explodes the knight, the pawn it takes, and the bishop on e6 and rook on c4; the c6 pawn survives.
    Position pos = load("4k3/8/2p1b3/3p4/2r5/4N3/8/4K3 w - - 0 1", Variant::Atomic);
    const Position before = pos;
    const Move m = uci(pos, "e3d5");
    const UndoInfo undo = pos.do_move(m);
    for (const char* s : {"d5", "e3", "e6", "c4"}) EXPECT_TRUE(pos.at(*parse_square(s)).empty()) << s;
    EXPECT_EQ(pos.at(*parse_square("c6")).type, PieceType::Pawn);
    pos.undo_move(m, undo);
    EXPECT_EQ(pos, before);
}

TEST(Atomic, ExplodingTheKingWinsAndKingsCannotCapture) {
    // Qxe7 blows up the black king next to it.
    Game game(load("4k3/4p3/8/8/8/8/8/K3Q3 w - - 0 1", Variant::Atomic));
    ASSERT_TRUE(game.play_uci("e1e7"));
    EXPECT_EQ(game.result().outcome, Outcome::WhiteWins);
    EXPECT_EQ(game.result().variant, VariantEnd::KingExploded);
    // The white king can't take the pawn on e2.
    const Position kings = load("4k3/8/8/8/8/8/4p3/4K3 w - - 0 1", Variant::Atomic);
    EXPECT_FALSE(parse_uci(kings, "e1e2"));
}

TEST(Atomic, TouchingKingsAreNeverInCheck) {
    // The black rook attacks e1, but the kings touch: no check, and Ke1-e2 next to the king is fine.
    const Position pos = load("8/8/8/8/8/3k4/8/r3K3 w - - 0 1", Variant::Atomic);
    EXPECT_TRUE(pos.in_check());  // kings on e1 and d3 don't touch yet
    const Position touching = load("8/8/8/8/8/8/3k4/r3K3 w - - 0 1", Variant::Atomic);
    EXPECT_FALSE(touching.in_check());
}

TEST(Crazyhouse, CapturesFillThePocketAndPiecesCanBeDropped) {
    Position pos = load("4k3/8/8/3n4/4P3/8/8/4K3 w - - 0 1", Variant::Crazyhouse);
    pos.make_move(uci(pos, "e4d5"));
    EXPECT_EQ(pos.pocket(Color::White, PieceType::Knight), 1);
    pos.make_move(uci(pos, "e8d7"));
    const Move drop = uci(pos, "N@f6");
    EXPECT_TRUE(drop.is_drop());
    EXPECT_EQ(to_san(pos, drop), "N@f6+");
    pos.make_move(drop);
    EXPECT_EQ(pos.pocket(Color::White, PieceType::Knight), 0);
    EXPECT_EQ(pos.at(*parse_square("f6")), (Piece{PieceType::Knight, Color::White}));
}

TEST(Crazyhouse, NoPawnDropsOnTheBackRanksAndPromotedPiecesReturnAsPawns) {
    const Position pos = load("4k3/8/8/8/8/8/8/4K3[P] w - - 0 1", Variant::Crazyhouse);
    for (const Move& m : pos.legal_moves()) {
        if (m.is_drop()) {
            EXPECT_TRUE(rank_of(m.to) != 0 && rank_of(m.to) != 7) << to_uci(m);
        }
    }
    // The queen on b7 was a pawn: taking it gives Black a pawn, not a queen.
    Position promo = load("4k3/1Q~6/2b5/8/8/8/8/4K3 b - - 0 1", Variant::Crazyhouse);
    promo.make_move(uci(promo, "c6b7"));
    EXPECT_EQ(promo.pocket(Color::Black, PieceType::Pawn), 1);
    EXPECT_EQ(promo.pocket(Color::Black, PieceType::Queen), 0);
}

TEST(PackedMove, DropsRoundTrip) {
    for (const PieceType t : {PieceType::Pawn, PieceType::Knight, PieceType::Bishop, PieceType::Rook, PieceType::Queen}) {
        const Move m = Move::drop(t, 36);
        EXPECT_EQ(PackedMove::pack(m).unpack(), m);
    }
}

// Standard chess is untouched: the variant fields stay at their defaults.
TEST(StandardUnchanged, NoVariantStateAndSameFen) {
    const Position pos = Position::start();
    EXPECT_EQ(pos.variant(), Variant::Standard);
    EXPECT_EQ(pos.fen(), StartFen);
    EXPECT_EQ(Position::start(Variant::Standard), pos);
    EXPECT_FALSE(parse_uci(pos, "N@e4"));
    EXPECT_EQ(game_result(pos), GameResult{});
}

}  // namespace
