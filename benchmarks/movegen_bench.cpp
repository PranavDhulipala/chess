// Move generation and perft microbenchmarks (track 2).
//
// Each pair compares the "before" (simple, allocating, copying) and the
// "after" (allocation-free, in place) way of doing the same work. Use
// benchmark::DoNotOptimize on results so the optimizer can't delete the work.

#include <benchmark/benchmark.h>

#include <cstdint>
#include <memory_resource>
#include <string_view>

#include "core/movelist.hpp"
#include "core/perft.hpp"
#include "core/position.hpp"
#include "util/arena.hpp"

namespace {

using namespace chess;

constexpr std::string_view Kiwipete = "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1";

const Position& kiwipete() {
    static const Position pos = *Position::from_fen(Kiwipete);
    return pos;
}

// --- one position, three ways to get its legal moves ------------------------

void BM_LegalMovesVector(benchmark::State& state) {
    for (auto _ : state) benchmark::DoNotOptimize(kiwipete().legal_moves());
}
BENCHMARK(BM_LegalMovesVector);

void BM_LegalMovesPmrArena(benchmark::State& state) {
    util::InlineArena<16 * 1024> storage;
    for (auto _ : state) {
        storage.resource().reset();
        benchmark::DoNotOptimize(kiwipete().legal_moves(&storage.resource()));
    }
}
BENCHMARK(BM_LegalMovesPmrArena);

void BM_GenerateMoveList(benchmark::State& state) {
    for (auto _ : state) {
        MoveList moves;
        kiwipete().generate(moves);
        benchmark::DoNotOptimize(moves.data());
        benchmark::ClobberMemory();
    }
}
BENCHMARK(BM_GenerateMoveList);

void BM_GenerateCapturesOnly(benchmark::State& state) {
    for (auto _ : state) {
        MoveList moves;
        kiwipete().generate<GenType::Captures>(moves);
        benchmark::DoNotOptimize(moves.data());
        benchmark::ClobberMemory();
    }
}
BENCHMARK(BM_GenerateCapturesOnly);

// --- copy/make versus make/unmake --------------------------------------------

void BM_CopyMake(benchmark::State& state) {
    MoveList moves;
    kiwipete().generate(moves);
    for (auto _ : state)
        for (const Move& m : moves) benchmark::DoNotOptimize(kiwipete().after(m));
    state.SetItemsProcessed(state.iterations() * static_cast<std::int64_t>(moves.size()));
}
BENCHMARK(BM_CopyMake);

void BM_MakeUnmake(benchmark::State& state) {
    MoveList moves;
    kiwipete().generate(moves);
    Position pos = kiwipete();
    for (auto _ : state) {
        for (const Move& m : moves) {
            const UndoInfo undo = pos.do_move(m);
            benchmark::DoNotOptimize(pos);
            pos.undo_move(m, undo);
        }
    }
    state.SetItemsProcessed(state.iterations() * static_cast<std::int64_t>(moves.size()));
}
BENCHMARK(BM_MakeUnmake);

// --- hashing -----------------------------------------------------------------

void BM_HashFromScratch(benchmark::State& state) {
    for (auto _ : state) benchmark::DoNotOptimize(kiwipete().compute_hash());
}
BENCHMARK(BM_HashFromScratch);

void BM_HashIncremental(benchmark::State& state) {
    for (auto _ : state) benchmark::DoNotOptimize(kiwipete().hash());
}
BENCHMARK(BM_HashIncremental);

// --- perft: before (vector + copy) and after (MoveList + make/unmake) ------

std::uint64_t perft_before(const Position& pos, int depth) {
    const auto moves = pos.legal_moves();  // a heap allocation per node
    if (depth == 1) return moves.size();
    std::uint64_t nodes = 0;
    for (const Move& m : moves) nodes += perft_before(pos.after(m), depth - 1);  // a copy per move
    return nodes;
}

void BM_PerftBefore(benchmark::State& state) {
    const int depth = static_cast<int>(state.range(0));
    std::uint64_t nodes = 0;
    for (auto _ : state) benchmark::DoNotOptimize(nodes = perft_before(Position::start(), depth));
    state.counters["nodes/s"] = benchmark::Counter(static_cast<double>(nodes), benchmark::Counter::kIsIterationInvariantRate);
}
BENCHMARK(BM_PerftBefore)->Arg(4)->Unit(benchmark::kMillisecond);

void BM_PerftAfter(benchmark::State& state) {
    const int depth = static_cast<int>(state.range(0));
    std::uint64_t nodes = 0;
    for (auto _ : state) benchmark::DoNotOptimize(nodes = perft(Position::start(), depth));
    state.counters["nodes/s"] = benchmark::Counter(static_cast<double>(nodes), benchmark::Counter::kIsIterationInvariantRate);
}
BENCHMARK(BM_PerftAfter)->Arg(4)->Unit(benchmark::kMillisecond);

}  // namespace
