// Track 2: memory and performance.
//
// This test program replaces the global operator new / delete, so it can
// count every heap allocation made between two points. That is how we prove
// "zero allocations per perft node".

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
#include "util/arena.hpp"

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
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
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
#if defined(_WIN32) && !defined(CHESS_CORE_STATIC)
    // chess_core.dll allocates with its own CRT's operator new: replacing it in
    // this .exe does not reach into the DLL (Windows has no symbol
    // interposition, unlike ELF). Track 3 lab material.
    GTEST_SKIP() << "allocations inside chess_core.dll are not counted";
#else
    const Position pos = Position::start();
    EXPECT_EQ(allocations_during([&] { (void)pos.legal_moves(); }), 1u);
#endif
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
    // Write these down and explain them in docs/labs/track02.md.
    static_assert(sizeof(Piece) == 2);
    static_assert(sizeof(Move) == 12 && alignof(Move) == 4);  // 4 + 4 + 1 + 1, padded to a multiple of 4
    static_assert(sizeof(PackedMove) == 2);
    static_assert(sizeof(Bitboard) == 8);
    SUCCEED() << "sizeof(Position) = " << sizeof(Position) << ", sizeof(MoveList) = " << sizeof(MoveList);
}

TEST(PackedMoveTest, RoundTripsEveryLegalMove) {
    random_games(10, 80, [](const Position&, const Move& m) {
        const PackedMove packed = PackedMove::pack(m);
        EXPECT_EQ(packed.unpack(), m) << to_uci(m);
    });
    const Move promo{52, 60, PieceType::Queen, MoveFlag::Promotion};
    EXPECT_EQ(PackedMove::pack(promo).unpack(), promo);
    EXPECT_NE(PackedMove::pack(promo), PackedMove::pack({52, 60, PieceType::Knight, MoveFlag::Promotion}));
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
// Allocators
// ---------------------------------------------------------------------------

TEST(ArenaTest, BumpAllocatesAlignedAndResets) {
    alignas(64) std::byte buffer[256];
    util::Arena arena{buffer};
    void* a = arena.allocate(3, 1);
    void* b = arena.allocate(8, 8);
    EXPECT_EQ(a, buffer);
    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(b) % 8, 0u);
    EXPECT_EQ(arena.used(), 16u);  // 3 bytes, 5 bytes padding, 8 bytes
    void* c = arena.allocate(16, 64);
    EXPECT_EQ(c, buffer + 64);
    EXPECT_THROW((void)arena.allocate(1000, 1), std::bad_alloc);
    arena.reset();
    EXPECT_EQ(arena.used(), 0u);
    EXPECT_EQ(arena.allocate(1, 1), buffer);
}

TEST(ArenaTest, PmrVectorInAnArenaDoesNotTouchTheHeap) {
    util::InlineArena<8192> storage;
    util::Arena& arena = storage.resource();
    const Position pos = fen(Kiwipete);  // (parsing a FEN allocates: do it outside)
    std::size_t size = 0;
    EXPECT_EQ(allocations_during([&] {
                  const auto moves = pos.legal_moves(&arena);  // std::pmr::vector<Move>
                  size = moves.size();
              }),
              0u);
    EXPECT_EQ(size, 48u);
    EXPECT_GT(arena.used(), 0u);
}

TEST(ArenaTest, CountingResourceSeesEveryAllocation) {
    util::CountingResource counter;
    {
        std::pmr::vector<int> v(&counter);
        for (int i = 0; i < 100; ++i) v.push_back(i);  // grows several times
        EXPECT_GT(counter.allocations(), 1u);
        EXPECT_GE(counter.bytes_in_use(), 100 * sizeof(int));
        std::pmr::vector<int> exact(&counter);
        exact.reserve(100);  // reserve: one allocation
    }
    EXPECT_EQ(counter.bytes_in_use(), 0u);  // everything was given back
    EXPECT_GE(counter.peak_bytes(), 100 * sizeof(int));
}

namespace {
struct Tracked {
    static inline int alive = 0;
    std::string name;
    int value;
    Tracked(std::string n, int v) : name(std::move(n)), value(v) { ++alive; }
    ~Tracked() { --alive; }
    Tracked(const Tracked&) = delete;
    Tracked& operator=(const Tracked&) = delete;
};
}  // namespace

TEST(PoolTest, CreatesInPlaceAndReusesSlots) {
    {
        util::ObjectPool<Tracked, 3> pool;
        Tracked* a = pool.create("a", 1);
        Tracked* b = pool.create("b", 2);
        Tracked* c = pool.create("c", 3);
        ASSERT_TRUE(a && b && c);
        EXPECT_EQ(b->name, "b");
        EXPECT_EQ(pool.create("d", 4), nullptr);  // full
        EXPECT_EQ(Tracked::alive, 3);
        pool.destroy(b);
        EXPECT_EQ(Tracked::alive, 2);
        Tracked* d = pool.create("d", 4);
        EXPECT_EQ(d, b);  // the freed slot is reused
        EXPECT_EQ(d->value, 4);
        EXPECT_EQ(pool.size(), 3u);
    }
    EXPECT_EQ(Tracked::alive, 0);  // the pool's destructor destroyed what was left (RAII)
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
