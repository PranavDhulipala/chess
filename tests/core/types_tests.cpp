/**
 * @file types_tests.cpp
 * @brief Modern C++ language and standard library features on the chess core
 *        types: compile-time checks, std::expected, ranges, span, templates
 *        and value semantics.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <format>
#include <map>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>

#include "core/bitboard.hpp"
#include "core/game.hpp"
#include "core/movelist.hpp"
#include "core/notation.hpp"
#include "core/position.hpp"

namespace {

using namespace chess;

constexpr std::string_view Kiwipete = "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1";

Position fen(std::string_view f) {
    auto p = Position::from_fen(f);
    EXPECT_TRUE(p.has_value()) << f;
    return p.value_or(Position::start());
}

Square sq(std::string_view name) { return *parse_square(name); }

std::set<std::string> squares_of(Bitboard bb) {
    std::set<std::string> out;
    for (const Square s : bb) out.insert(square_name(s));
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------
// Value types and compile time
// ---------------------------------------------------------------------------

TEST(Values, PositionIsARuleOfZeroValueType) {
    // Nothing to write by hand: the compiler's copy/move are correct and noexcept.
    static_assert(std::is_nothrow_copy_constructible_v<Position>);
    static_assert(std::is_nothrow_move_constructible_v<Position>);
    static_assert(std::is_trivially_copyable_v<Position>);  // just bytes: memcpy-able
    static_assert(std::is_trivially_copyable_v<Move>);
    static_assert(std::equality_comparable<Position>);

    Position a = Position::start();
    Position b = a;  // an independent copy
    b.make_move(*parse_uci(b, "e2e4"));
    EXPECT_NE(a, b);
    EXPECT_EQ(a, Position::start());
}

TEST(Values, BitboardIsAStrongType) {
    static_assert(!std::is_convertible_v<std::uint64_t, Bitboard>, "explicit: no accidental conversions");
    static_assert(!std::is_convertible_v<Bitboard, std::uint64_t>);
    static_assert(sizeof(Bitboard) == 8);
    constexpr Bitboard b = Bitboard::of(0) | Bitboard::of(63);
    static_assert(b.contains(0) && b.contains(63) && !b.contains(1));
}

TEST(CompileTime, AttackTablesAreConstantExpressions) {
    // The tables are constexpr: usable where a constant is required. (bitboard.hpp
    // also static_asserts a few entries, so wrong tables don't even compile.)
    constexpr Bitboard knight_g1 = KnightAttacks[6];
    EXPECT_NE(knight_g1.bits(), 0u);
    EXPECT_EQ(squares_of(KnightAttacks[sq("g1")]), (std::set<std::string>{"e2", "f3", "h3"}));
    EXPECT_EQ(squares_of(KnightAttacks[sq("e4")]),
              (std::set<std::string>{"d2", "f2", "c3", "g3", "c5", "g5", "d6", "f6"}));
    EXPECT_EQ(squares_of(KingAttacks[sq("h8")]), (std::set<std::string>{"g8", "g7", "h7"}));
    EXPECT_EQ(squares_of(KingAttacks[sq("d4")]).size(), 8u);
    EXPECT_EQ(squares_of(pawn_attacks_of(Color::White)[sq("a2")]), (std::set<std::string>{"b3"}));
    EXPECT_EQ(squares_of(pawn_attacks_of(Color::Black)[sq("e7")]), (std::set<std::string>{"d6", "f6"}));
}

TEST(CompileTime, EveryKnightAttackIsSymmetric) {
    for (Square a = 0; a < 64; ++a)
        for (const Square b : KnightAttacks[static_cast<std::size_t>(a)])
            EXPECT_TRUE(KnightAttacks[static_cast<std::size_t>(b)].contains(a)) << square_name(a) << square_name(b);
}

TEST(Ranges, BitboardIsARange) {
    static_assert(std::ranges::input_range<Bitboard>);
    const Bitboard corners = Bitboard::of(0) | Bitboard::of(7) | Bitboard::of(56) | Bitboard::of(63);
    std::vector<Square> squares;
    std::ranges::copy(corners, std::back_inserter(squares));
    EXPECT_EQ(squares, (std::vector<Square>{0, 7, 56, 63}));
    EXPECT_EQ(std::ranges::distance(corners.begin(), corners.end()), 4);
}

// ---------------------------------------------------------------------------
// Templates: generate<GenType>
// ---------------------------------------------------------------------------

TEST(Templates, CapturesAreTheCapturingMoves) {
    for (const std::string_view f : {StartFen, Kiwipete, std::string_view("8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1"),
                                     std::string_view("rnbqkbnr/ppp1p1pp/8/3pPp2/8/8/PPPP1PPP/RNBQKBNR w KQkq f6 0 3")}) {
        const Position pos = fen(f);
        MoveList all, caps;
        pos.generate<GenType::All>(all);
        pos.generate<GenType::Captures>(caps);
        const auto captures = std::ranges::count_if(all, [&](const Move& m) { return pos.is_capture(m); });
        EXPECT_EQ(static_cast<std::ptrdiff_t>(caps.size()), captures) << f;
        for (const Move& m : caps) EXPECT_TRUE(pos.is_capture(m) && all.contains(m)) << f << ' ' << to_uci(m);
    }
}

TEST(Templates, KiwipeteHas8Captures) {
    MoveList caps;
    fen(Kiwipete).generate<GenType::Captures>(caps);
    EXPECT_EQ(caps.size(), 8u);  // the published perft(1) capture count
}

TEST(Templates, EnPassantIsACapture) {
    const Position pos = fen("rnbqkbnr/ppp1p1pp/8/3pPp2/8/8/PPPP1PPP/RNBQKBNR w KQkq f6 0 3");
    MoveList caps;
    pos.generate<GenType::Captures>(caps);
    EXPECT_TRUE(caps.contains(*parse_uci(pos, "e5f6")));
}

// ---------------------------------------------------------------------------
// std::expected, std::variant, std::span, std::string_view
// ---------------------------------------------------------------------------

TEST(Expected, FenErrorsAreValuesWithMessages) {
    const auto bad = Position::from_fen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNX w KQkq - 0 1");
    ASSERT_FALSE(bad.has_value());
    EXPECT_NE(bad.error().find("'X'"), std::string::npos);
    // Without exceptions the caller decides: test, then use the value or the error.
    const auto good = Position::from_fen(StartFen);
    ASSERT_TRUE(good);
    EXPECT_EQ(good->side_to_move(), Color::White);
    EXPECT_EQ(Position::from_fen("nonsense").value_or(Position{}), Position{});
}

TEST(Span, MoveListConvertsToSpan) {
    MoveList list;
    Position::start().generate(list);
    const std::span<const Move> view = list;
    EXPECT_EQ(view.size(), 20u);
    EXPECT_EQ(view.data(), list.data());  // a view, not a copy
    EXPECT_EQ(view.first(3).size(), 3u);
}

TEST(Types, PieceAndColorNames) {
    EXPECT_EQ(color_name(Color::Black), "Black");
    EXPECT_EQ(piece_name(PieceType::Knight), "knight");
    EXPECT_EQ(piece_name(PieceType::None), "nothing");
    for (const PieceType t : {PieceType::Pawn, PieceType::Knight, PieceType::Bishop, PieceType::Rook, PieceType::Queen, PieceType::King})
        EXPECT_EQ(parse_piece_name(piece_name(t)), t);
    EXPECT_EQ(parse_piece_name("nothing"), std::nullopt);
    EXPECT_EQ(parse_piece_name("Knight"), std::nullopt);
}
