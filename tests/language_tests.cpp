// Track 1: modern C++ language and standard library, on the chess core.

#include <gtest/gtest.h>

#include <algorithm>
#include <format>
#include <map>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <variant>
#include <vector>

#include "core/bitboard.hpp"
#include "core/format.hpp"
#include "core/game.hpp"
#include "core/move_query.hpp"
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
    EXPECT_LT(Bitboard::of(1), Bitboard::of(2));  // <=> defaulted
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
// Templates: generate<GenType>, concepts
// ---------------------------------------------------------------------------

TEST(Templates, CapturesAndQuietsPartitionAllMoves) {
    for (const std::string_view f : {StartFen, Kiwipete, std::string_view("8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1"),
                                     std::string_view("rnbqkbnr/ppp1p1pp/8/3pPp2/8/8/PPPP1PPP/RNBQKBNR w KQkq f6 0 3")}) {
        const Position pos = fen(f);
        MoveList all, caps, quiets;
        pos.generate<GenType::All>(all);
        pos.generate<GenType::Captures>(caps);
        pos.generate<GenType::Quiets>(quiets);
        EXPECT_EQ(caps.size() + quiets.size(), all.size()) << f;
        for (const Move& m : caps) EXPECT_TRUE(pos.is_capture(m) && all.contains(m)) << f << ' ' << to_uci(m);
        for (const Move& m : quiets) EXPECT_TRUE(!pos.is_capture(m) && all.contains(m)) << f << ' ' << to_uci(m);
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

TEST(Concepts, MoveSinkAcceptsAnyContainerWithPushBack) {
    static_assert(MoveSink<std::vector<Move>>);
    static_assert(MoveSink<MoveList>);
    static_assert(MoveSink<std::pmr::vector<Move>>);
    static_assert(!MoveSink<std::set<Move>>);  // no push_back
    static_assert(!MoveSink<int>);
    static_assert(MoveRange<MoveList> && MoveRange<std::vector<Move>>);
    static_assert(!MoveRange<std::vector<int>>);

    std::vector<Move> v;
    append_legal_moves(Position::start(), v);
    EXPECT_EQ(v.size(), 20u);
    MoveList quiet;
    append_legal_moves<GenType::Quiets>(Position::start(), quiet);
    EXPECT_EQ(quiet.size(), 20u);
}

// ---------------------------------------------------------------------------
// Ranges and algorithms over moves
// ---------------------------------------------------------------------------

TEST(Ranges, CapturesViewIsLazyAndFilters) {
    const Position pos = fen(Kiwipete);
    const std::vector<Move> moves = pos.legal_moves();  // an lvalue: the view may refer to it
    auto caps = captures(pos, moves);
    EXPECT_EQ(std::ranges::distance(caps), 8);
    EXPECT_TRUE(std::ranges::all_of(caps, [&](const Move& m) { return pos.is_capture(m); }));
    // captures(pos, pos.legal_moves());   // does not compile: the vector would die first
}

TEST(Ranges, MovesOfAPieceType) {
    const Position pos = Position::start();
    const auto moves = pos.legal_moves();
    EXPECT_EQ(std::ranges::distance(moves_of(pos, moves, PieceType::Knight)), 4);
    EXPECT_EQ(std::ranges::distance(moves_of(pos, moves, PieceType::Pawn)), 16);
}

TEST(Ranges, UciStringsFromAnyMoveRange) {
    const Position pos = Position::start();
    MoveList list;
    pos.generate(list);
    const auto from_list = uci_strings(list);
    const auto from_view = uci_strings(moves_of(pos, list, PieceType::Knight));
    EXPECT_EQ(from_list.size(), 20u);
    EXPECT_EQ(std::set<std::string>(from_view.begin(), from_view.end()),
              (std::set<std::string>{"b1a3", "b1c3", "g1f3", "g1h3"}));
}

TEST(Algorithms, MvvLvaOrdering) {
    // White can take the queen on d5 with a pawn or a rook, or a knight on h5 with the queen.
    const Position pos = fen("4k3/8/8/3q3n/4P3/8/3R4/3QK3 w - - 0 1");
    std::vector<Move> moves = pos.legal_moves();
    order_moves(pos, moves);
    ASSERT_GE(moves.size(), 3u);
    EXPECT_EQ(to_uci(moves[0]), "e4d5");  // pawn takes queen
    EXPECT_EQ(to_uci(moves[1]), "d2d5");  // rook takes queen
    EXPECT_EQ(to_uci(moves[2]), "d1h5");  // queen takes knight
    EXPECT_FALSE(pos.is_capture(moves[3]));
}

TEST(Algorithms, MaterialAndPieceCounts) {
    const Position pos = fen(Kiwipete);
    EXPECT_EQ(material_balance(Position::start()), 0);
    EXPECT_EQ(piece_counts(pos, Color::White)[static_cast<std::size_t>(PieceType::Pawn)], 8);
    EXPECT_EQ(material_balance(fen("4k3/8/8/8/8/8/8/Q3K3 w - - 0 1")), 900);
}

TEST(Containers, SortedSanAndMaps) {
    const Position pos = Position::start();
    const auto moves = pos.legal_moves();
    const auto san = sorted_san(pos, moves);
    EXPECT_TRUE(std::ranges::is_sorted(san));
    EXPECT_EQ(san.front(), "Na3");

    // Count moves by the piece that makes them: std::map keeps keys ordered.
    std::map<char, int> by_piece;
    for (const Move& m : moves) ++by_piece[piece_letter(pos.at(m.from).type)];
    EXPECT_EQ(by_piece, (std::map<char, int>{{'N', 4}, {'P', 16}}));
}

TEST(Containers, UnorderedMapKeyedByPosition) {
    // Repetition counting with std::hash<Position> (which returns the Zobrist key).
    Game game;
    for (const char* uci : {"g1f3", "g8f6", "f3g1", "f6g8", "g1f3", "g8f6", "f3g1", "f6g8"}) game.play_uci(uci);
    std::unordered_map<Position, int, PositionHash, decltype([](const Position& a, const Position& b) {
                           return a.same_position(b);
                       })>
        seen;
    for (const Position& p : game.positions()) ++seen[p];
    EXPECT_EQ(seen[Position::start()], 3);
    EXPECT_EQ(seen.size(), 4u);
    EXPECT_EQ(game.result().reason, EndReason::ThreefoldRepetition);
}

// ---------------------------------------------------------------------------
// std::format
// ---------------------------------------------------------------------------

TEST(Format, Move) {
    const Move e4{sq("e2"), sq("e4"), PieceType::None, MoveFlag::DoublePush};
    EXPECT_EQ(std::format("{}", e4), "e2e4");
    EXPECT_EQ(std::format("[{:>6}]", e4), "[  e2e4]");  // the string_view spec is reused
    EXPECT_EQ(std::format("{}", Move{sq("e7"), sq("e8"), PieceType::Queen, MoveFlag::Promotion}), "e7e8q");
}

TEST(Format, PieceAndPosition) {
    EXPECT_EQ(std::format("{}{}", Piece{PieceType::Knight, Color::White}, Piece{PieceType::King, Color::Black}), "Nk");
    EXPECT_EQ(std::format("{}", Position::start()), StartFen);
    const std::string board = std::format("{:b}", Position::start());
    EXPECT_EQ(board, ascii_board(Position::start()));
    EXPECT_NE(board.find("r n b q k b n r"), std::string::npos);
}

TEST(Format, Bitboard) {
    EXPECT_EQ(std::format("{:x}", KnightAttacks[sq("e4")]), "0x0000284400442800");
    const std::string grid = std::format("{}", Bitboard::of(sq("a8")) | Bitboard::of(sq("h1")));
    EXPECT_EQ(grid.substr(0, 9), "x.......\n");
    EXPECT_EQ(grid.substr(grid.size() - 9), ".......x\n");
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
