/**
 * @file memory_tests.cpp
 * @brief Memory and performance: heap allocations, data layout, make/unmake,
 *        the move list, fast perft and Zobrist hashing.
 *
 * This test program replaces the global operator new / delete, so it can
 * count every heap allocation made between two points. That is how we prove
 * "zero allocations per perft node".
 */

#include <gtest/gtest.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <memory_resource>
#include <new>
#include <random>
#include <string>
#include <type_traits>
#include <unordered_set>
#include <vector>

#include "core/bitboard.hpp"
#include "core/game.hpp"
#include "core/movelist.hpp"
#include "core/notation.hpp"
#include "core/perft.hpp"
#include "core/position.hpp"
#include "core/zobrist.hpp"

// ---------------------------------------------------------------------------
// Counting allocator: every `new` in this program goes through here.
// ---------------------------------------------------------------------------
namespace {
std::atomic<std::size_t> g_allocations{0};
}

// GCC warns that free() doesn't match new, not seeing that our new uses malloc.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"
#endif

void* operator new(std::size_t size) {
    g_allocations.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(size == 0 ? 1 : size)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
// The analyzer models the standard delete, not this replacement, and reports a double free.
void operator delete(void* p, std::size_t) noexcept { std::free(p); }  // NOLINT(clang-analyzer-cplusplus.NewDelete)
// The standard library's array and nothrow forms forward to the two above,
// but a sanitizer runtime (ASan) replaces them with its own, which would pair
// ASan's nothrow new (gtest uses it) with our free(): "alloc-dealloc-mismatch".
// So replace them too. (Aligned forms: we don't use them.)
void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
    try {
        return ::operator new(size);
    } catch (...) {
        return nullptr;
    }
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void* operator new[](std::size_t size, const std::nothrow_t& tag) noexcept { return ::operator new(size, tag); }
void operator delete(void* p, const std::nothrow_t&) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { std::free(p); }

namespace {

using namespace chess;

constexpr std::string_view Kiwipete = "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1";

// Allocations made while running f.
template <class F>
std::size_t allocations_during(F&& f) {
    const std::size_t before = g_allocations.load();
    f();
    return g_allocations.load() - before;
}

Position fen(std::string_view f) { return Position::from_fen(f).value(); }

// Plays random legal moves, calling check(position) after each.
template <class Check>
void random_games(int games, int plies, Check check) {
    std::mt19937 rng(7);
    for (int g = 0; g < games; ++g) {
        Position pos = g % 2 ? fen(Kiwipete) : Position::start();
        for (int ply = 0; ply < plies; ++ply) {
            MoveList moves;
            pos.generate(moves);
            if (moves.empty()) break;
            const Move m = moves[std::uniform_int_distribution<std::size_t>(0, moves.size() - 1)(rng)];
            check(pos, m);
            pos.make_move(m);
        }
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// Allocation-free move generation
// ---------------------------------------------------------------------------

// The optimizer may remove a new/delete pair whose result is never used (GCC
// does), so the pointer escapes into a global the compiler can't see through.
std::unique_ptr<int> g_sink;

TEST(Allocations, CounterWorks) {
    EXPECT_GE(allocations_during([] { g_sink = std::make_unique<int>(1); }), 1u);
    g_sink.reset();
    EXPECT_EQ(allocations_during([] { int x = 1; (void)x; }), 0u);
}

TEST(Allocations, GenerateIntoMoveListNeverAllocates) {
    const Position pos = fen(Kiwipete);
    std::size_t count = 0;
    EXPECT_EQ(allocations_during([&] {
                  MoveList moves;
                  pos.generate(moves);
                  count = moves.size();
              }),
              0u);
    EXPECT_EQ(count, 48u);
}

TEST(Allocations, PerftAllocatesNothingPerNode) {
    std::uint64_t nodes = 0;
    const Position start = Position::start();
    const Position kiwi = fen(Kiwipete);
    EXPECT_EQ(allocations_during([&] { nodes = perft(start, 4) + perft(kiwi, 3); }), 0u);
    EXPECT_EQ(nodes, 197'281u + 97'862u);
}

TEST(Allocations, LegalMovesVectorAllocatesOnce) {
    const Position pos = Position::start();
    EXPECT_EQ(allocations_during([&] { (void)pos.legal_moves(); }), 1u);
}

TEST(MoveListTest, BasicsAndLayout) {
    static_assert(MoveList::Capacity >= 218, "the most legal moves in any chess position");
    static_assert(std::is_nothrow_default_constructible_v<MoveList>);
    MoveList list;
    EXPECT_TRUE(list.empty());
    list.push_back({12, 28, PieceType::None, MoveFlag::DoublePush});
    list.push_back({6, 21});
    ASSERT_EQ(list.size(), 2u);
    EXPECT_EQ(list[1].to, 21);
    const MoveList copy = list;
    EXPECT_EQ(copy.size(), 2u);
    EXPECT_EQ(copy[0], list[0]);
    list.clear();
    EXPECT_TRUE(list.empty());
}

TEST(Layout, SizesAndAlignment) {
    static_assert(sizeof(Piece) == 2);
    static_assert(sizeof(Move) == 12 && alignof(Move) == 4);  // 4 + 4 + 1 + 1, padded to a multiple of 4
    static_assert(sizeof(Bitboard) == 8);
    SUCCEED() << "sizeof(Position) = " << sizeof(Position) << ", sizeof(MoveList) = " << sizeof(MoveList);
}

// ---------------------------------------------------------------------------
// Make / unmake and Zobrist hashing
// ---------------------------------------------------------------------------

TEST(MakeUnmake, RestoresThePositionExactly) {
    random_games(20, 100, [](const Position& pos, const Move&) {
        MoveList moves;
        pos.generate(moves);
        Position scratch = pos;
        for (const Move& m : moves) {
            const UndoInfo undo = scratch.do_move(m);
            EXPECT_EQ(scratch, pos.after(m)) << pos.fen() << ' ' << to_uci(m);  // same as copy-make
            scratch.undo_move(m, undo);
            ASSERT_EQ(scratch, pos) << pos.fen() << ' ' << to_uci(m);
        }
    });
}

TEST(Zobrist, KeysAreDistinct) {
    std::unordered_set<std::uint64_t> keys;
    for (const auto& per_square : zobrist::keys.piece) keys.insert(per_square.begin(), per_square.end());
    keys.insert(zobrist::keys.black_to_move);
    keys.insert(zobrist::keys.castling.begin() + 1, zobrist::keys.castling.end());
    keys.insert(zobrist::keys.en_passant_file.begin(), zobrist::keys.en_passant_file.end());
    EXPECT_EQ(keys.size(), 12u * 64 + 1 + 15 + 8);
    EXPECT_EQ(zobrist::keys.castling[0], 0u);
}

TEST(Zobrist, IncrementalHashMatchesFromScratch) {
    // The invariant: after any sequence of moves, hash() == compute_hash().
    EXPECT_EQ(Position().hash(), 0u);
    EXPECT_EQ(Position::start().hash(), Position::start().compute_hash());
    EXPECT_NE(Position::start().hash(), 0u);
    random_games(30, 150, [](const Position& pos, const Move& m) {
        ASSERT_EQ(pos.hash(), pos.compute_hash()) << pos.fen();
        const Position next = pos.after(m);
        ASSERT_EQ(next.hash(), next.compute_hash()) << pos.fen() << ' ' << to_uci(m);
    });
}

TEST(Zobrist, SpecialMovesAndTranspositions) {
    // Castling, en passant and promotion all keep the invariant...
    for (const auto& [f, uci] : std::vector<std::pair<std::string_view, std::string_view>>{
             {Kiwipete, "e1g1"},
             {Kiwipete, "e1c1"},
             {"rnbqkbnr/ppp1p1pp/8/3pPp2/8/8/PPPP1PPP/RNBQKBNR w KQkq f6 0 3", "e5f6"},
             {"8/P6k/8/8/8/8/8/K7 w - - 0 1", "a7a8n"},
         }) {
        const Position p = fen(f).after(*parse_uci(fen(f), uci));
        EXPECT_EQ(p.hash(), p.compute_hash()) << f << ' ' << uci;
    }
    // ...and different move orders reaching the same position give the same hash.
    Game a, b;
    for (const char* m : {"e2e4", "e7e5", "g1f3", "b8c6"}) a.play_uci(m);
    for (const char* m : {"g1f3", "b8c6", "e2e4", "e7e5"}) b.play_uci(m);
    EXPECT_EQ(a.position().hash(), b.position().hash());
    // The side to move, castling rights and en passant square are part of the hash.
    EXPECT_NE(fen("4k3/8/8/8/8/8/8/4K3 w - - 0 1").hash(), fen("4k3/8/8/8/8/8/8/4K3 b - - 0 1").hash());
    EXPECT_NE(fen("4k2r/8/8/8/8/8/8/4K3 w k - 0 1").hash(), fen("4k2r/8/8/8/8/8/8/4K3 w - - 0 1").hash());
}

// ---------------------------------------------------------------------------
// Perft still right (the published numbers), now with make/unmake
// ---------------------------------------------------------------------------

TEST(PerftFast, PublishedCounts) {
    EXPECT_EQ(perft(Position::start(), 5), 4'865'609u);
    EXPECT_EQ(perft(fen(Kiwipete), 4), 4'085'603u);
    EXPECT_EQ(perft(fen("8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1"), 5), 674'624u);
    EXPECT_EQ(perft(fen("r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1"), 4), 422'333u);
}
