// Track 9: our own engine. Evaluation, transposition table, search (mates,
// tactics, determinism, feature switches), Lazy SMP, time limits, and the
// UCI server (in-process and as the chesscpp_engine program).

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/notation.hpp"
#include "core/position.hpp"
#include "engine/uci_engine.hpp"
#include "search/evaluator.hpp"
#include "search/search.hpp"
#include "search/time_manager.hpp"
#include "search/tt.hpp"
#include "search/uci_server.hpp"

using namespace chess;
using namespace chess::search;
using namespace std::chrono_literals;

namespace {

Position fen(std::string_view f) {
    auto p = Position::from_fen(f);
    EXPECT_TRUE(p.has_value()) << f;
    return p ? *p : Position::start();
}

// The same position with colours swapped (board mirrored top to bottom).
Position color_flipped(const Position& pos) {
    std::string board;
    for (int rank = 0; rank < 8; ++rank) {  // rank 1 becomes rank 8, written first
        int empty = 0;
        for (int file = 0; file < 8; ++file) {
            Piece p = pos.at(make_square(file, rank));
            if (p.empty()) {
                ++empty;
                continue;
            }
            if (empty) board += static_cast<char>('0' + std::exchange(empty, 0));
            p.color = ~p.color;
            board += to_char(p);
        }
        if (empty) board += static_cast<char>('0' + empty);
        if (rank < 7) board += '/';
    }
    return fen(board + (pos.side_to_move() == Color::White ? " b - - 0 1" : " w - - 0 1"));
}

bool is_legal(const Position& pos, const Move& m) {
    const auto moves = pos.legal_moves();
    return std::ranges::find(moves, m) != moves.end();
}

Result search_depth(std::string_view position, int depth, Options options = {}) {
    Search search(options);
    Limits limits;
    limits.depth = depth;
    return search.go(fen(position), {}, limits);
}

// Puzzles, checked with Stockfish 17.
constexpr std::string_view MateIn1 = "6k1/5ppp/8/8/8/8/5PPP/3R2K1 w - - 0 1";                        // Rd8#
constexpr std::string_view ScholarsMate = "r1bqkb1r/pppp1ppp/2n2n2/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR w KQkq - 4 4";  // Qxf7#
constexpr std::string_view MateIn2 = "kbK5/pp6/1P6/8/8/8/8/R7 w - - 0 1";                            // Ra6!
constexpr std::string_view MateIn2Black = "6k1/pp4p1/2p5/2bp4/8/P5Pb/1P3rrP/2BRRN1K b - - 0 1";      // Rg1+!
constexpr std::string_view MateIn3 = "r1b1kb1r/pppp1ppp/5q2/4n3/3KP3/2N3PN/PPP4P/R1BQ1B1R b kq - 0 1";
constexpr std::string_view MateIn3b = "2r3k1/p4p2/3Rp2p/1p2P1pK/8/1P4P1/P3Q2P/1q6 b - - 0 1";
constexpr std::string_view KnightFork = "4k3/6pp/8/1q6/4N3/8/6PP/4K3 w - - 0 1";                     // Nd6+ wins the queen
constexpr std::string_view Skewer = "8/8/8/q3k3/7R/8/5PPP/6K1 w - - 0 1";                            // Rh5+ wins the queen
constexpr std::string_view Middlegame = "r1bq1rk1/pp2bppp/2n1pn2/3p4/2PP4/2N2N2/PP2BPPP/R2QKB1R w KQ - 0 9";

}  // namespace

// ---------------------------------------------------------------------------
// Evaluation
// ---------------------------------------------------------------------------

TEST(Eval, StartPositionIsBalanced) {
    EXPECT_EQ(PestoEvaluator{}.evaluate(Position::start()), 0);
}

TEST(Eval, IsFromTheSideToMovesPointOfView) {
    const PestoEvaluator eval;
    const Position white_up_a_queen = fen("4k3/8/8/8/8/8/8/3QK3 w - - 0 1");
    EXPECT_GT(eval.evaluate(white_up_a_queen), 800);
    EXPECT_LT(eval.evaluate(fen("4k3/8/8/8/8/8/8/3QK3 b - - 0 1")), -800);
}

TEST(Eval, IsColourSymmetric) {
    const PestoEvaluator eval;
    for (const auto f : {Middlegame, KnightFork, MateIn3, MateIn3b, Skewer}) {
        const Position p = fen(f);
        EXPECT_EQ(eval.evaluate(p), eval.evaluate(color_flipped(p))) << f;
    }
}

TEST(Eval, TaperedKingWantsTheCentreInTheEndgame) {
    const PestoEvaluator eval;
    // Pawn endgame: phase 0, so only the endgame tables count.
    const int centre = eval.evaluate(fen("8/4p3/8/4k3/8/3K4/4P3/8 w - - 0 1"));
    const int corner = eval.evaluate(fen("8/4p3/8/4k3/8/8/4P3/K7 w - - 0 1"));
    EXPECT_GT(centre, corner + 30);
}

// ---------------------------------------------------------------------------
// Transposition table
// ---------------------------------------------------------------------------

TEST(TT, StoreThenProbe) {
    TranspositionTable tt(1);
    const Move e2e4{12, 28, PieceType::None, MoveFlag::DoublePush};
    tt.store(0x1234'5678'9ABC'DEF0ULL, e2e4, 123, 7, Bound::Lower);
    const auto e = tt.probe(0x1234'5678'9ABC'DEF0ULL);
    ASSERT_TRUE(e.has_value());
    EXPECT_EQ(e->move.from, 12);
    EXPECT_EQ(e->move.to, 28);
    EXPECT_EQ(e->score, 123);
    EXPECT_EQ(e->depth, 7);
    EXPECT_EQ(e->bound, Bound::Lower);
    EXPECT_FALSE(tt.probe(0x1234'5678'9ABC'DEF1ULL).has_value());
}

TEST(TT, PromotionMoveAndNegativeScoresRoundTrip) {
    TranspositionTable tt(1);
    const Move promo{52, 60, PieceType::Knight, MoveFlag::Promotion};
    tt.store(42, promo, -mate_in(5), 3, Bound::Exact);
    const auto e = tt.probe(42);
    ASSERT_TRUE(e.has_value());
    EXPECT_EQ(e->move, promo);
    EXPECT_EQ(e->score, -mate_in(5));
}

TEST(TT, MateScoresAreStoredRelativeToTheNode) {
    // Found at ply 3: "mate in 5 plies from the root" = "mate in 2 plies from here".
    EXPECT_EQ(score_to_tt(mate_in(5), 3), mate_in(2));
    EXPECT_EQ(score_to_tt(mated_in(6), 4), mated_in(2));
    // Read back at ply 7 (another path): mate in 2 from here = mate in 9 from the root.
    EXPECT_EQ(score_from_tt(mate_in(2), 7), mate_in(9));
    EXPECT_EQ(score_from_tt(mated_in(2), 7), mated_in(9));
    // Normal scores pass through.
    EXPECT_EQ(score_to_tt(250, 10), 250);
    EXPECT_EQ(score_from_tt(-250, 10), -250);
    for (int ply = 0; ply < 50; ++ply)
        for (const int s : {mate_in(ply + 3), mated_in(ply + 1), 0, 77})
            EXPECT_EQ(score_from_tt(score_to_tt(s, ply), ply), s);
}

TEST(TT, ReplacementPrefersDeepAndCurrentEntries) {
    TranspositionTable tt(1);
    const std::uint64_t stride = tt.bucket_count();  // keys k, k+stride, ... share one bucket
    // Fill a bucket with depths 10, 2, 8, 6, then add a fifth position.
    const int depths[] = {10, 2, 8, 6};
    for (std::uint64_t i = 0; i < 4; ++i) tt.store(7 + i * stride, Move{}, 0, depths[i], Bound::Exact);
    tt.store(7 + 4 * stride, Move{}, 0, 5, Bound::Exact);
    EXPECT_FALSE(tt.probe(7 + 1 * stride).has_value()) << "the shallowest entry is replaced";
    for (const std::uint64_t i : {0, 2, 3, 4}) EXPECT_TRUE(tt.probe(7 + i * stride).has_value()) << i;

    // In the next search, old entries lose to new ones even when deeper.
    tt.new_search();
    tt.new_search();
    tt.store(7 + 5 * stride, Move{}, 0, 1, Bound::Exact);
    EXPECT_TRUE(tt.probe(7 + 5 * stride).has_value());
}

TEST(TT, SamePositionKeepsItsMoveAndItsDepth) {
    TranspositionTable tt(1);
    const Move m{12, 28};
    tt.store(99, m, 10, 9, Bound::Exact);
    tt.store(99, Move{}, 20, 9, Bound::Upper);  // no move: the old one stays
    auto e = tt.probe(99);
    ASSERT_TRUE(e);
    EXPECT_EQ(e->move, m);
    EXPECT_EQ(e->score, 20);
    tt.store(99, Move{}, 30, 2, Bound::Upper);  // much shallower, inexact: ignored
    e = tt.probe(99);
    EXPECT_EQ(e->depth, 9);
    EXPECT_EQ(e->score, 20);
}

TEST(TT, ConcurrentWritersNeverProduceATornEntry) {
    // Each key stores a score derived from the key. If a probe ever matched
    // a slot mixing two writers' words, the score would not match the key.
    TranspositionTable tt(1);
    const std::uint64_t stride = tt.bucket_count();
    std::atomic<int> bad{0}, hits{0};
    auto hammer = [&](int seed) {
        for (int i = 0; i < 200'000; ++i) {
            const std::uint64_t k = 3 + static_cast<std::uint64_t>((i * 7 + seed) % 12) * stride;  // 12 keys, one bucket
            const int score = static_cast<int>(k / stride) * 10;
            tt.store(k, Move{}, score, (i + seed) % 20, Bound::Exact);
            if (const auto e = tt.probe(k ^ stride)) {  // some other key of the bucket
                ++hits;
                if (e->score != static_cast<int>((k ^ stride) / stride) * 10) ++bad;
            }
        }
    };
    std::vector<std::jthread> threads;
    for (int t = 0; t < 4; ++t) threads.emplace_back(hammer, t);
    threads.clear();
    EXPECT_EQ(bad.load(), 0);
    EXPECT_GT(hits.load(), 0);
}

TEST(TT, HashfullAndClear) {
    TranspositionTable tt(1);
    EXPECT_EQ(tt.hashfull(), 0);
    for (std::uint64_t k = 1; k < 100'000; ++k) tt.store(k * 0x9E3779B97F4A7C15ULL, Move{}, 0, 1, Bound::Exact);
    EXPECT_GT(tt.hashfull(), 500);
    tt.clear();
    EXPECT_EQ(tt.hashfull(), 0);
}

// ---------------------------------------------------------------------------
// Search: mates and tactics
// ---------------------------------------------------------------------------

TEST(Search, MateInOne) {
    for (const auto f : {MateIn1, ScholarsMate}) {
        const Result r = search_depth(f, 4);
        EXPECT_EQ(r.score, mate_in(1)) << f;
        EXPECT_EQ(mate_moves(r.score), 1);
    }
    EXPECT_EQ(to_uci(search_depth(MateIn1, 4).best), "d1d8");
    EXPECT_EQ(to_uci(search_depth(ScholarsMate, 4).best), "h5f7");
}

TEST(Search, MateInTwo) {
    const Result r = search_depth(MateIn2, 6);
    EXPECT_EQ(r.score, mate_in(3));
    EXPECT_EQ(to_uci(r.best), "a1a6");
    const Result b = search_depth(MateIn2Black, 6);
    EXPECT_EQ(b.score, mate_in(3));
    EXPECT_EQ(to_uci(b.best), "g2g1");
}

TEST(Search, MateInThree) {
    for (const auto f : {MateIn3, MateIn3b}) {
        const Result r = search_depth(f, 8);
        EXPECT_EQ(r.score, mate_in(5)) << f;
        EXPECT_EQ(mate_moves(r.score), 3);
        // The PV is the mating line: play it out and it ends in checkmate.
        Position p = fen(f);
        for (const Move& m : r.pv) p.make_move(m);
        EXPECT_TRUE(p.in_check() && p.legal_moves().empty()) << f;
    }
}

TEST(Search, SeesItIsBeingMated) {
    // The mate-in-2 puzzle after 1.Ra6: Black is mated next move whatever it does.
    const Result r = search_depth("kbK5/pp6/RP6/8/8/8/8/8 b - - 1 1", 5);
    EXPECT_EQ(r.score, mated_in(2));
    EXPECT_EQ(mate_moves(r.score), -1);
}

TEST(Search, NoLegalMoves) {
    const Result mated = search_depth("R5k1/5ppp/8/8/8/8/5PPP/6K1 b - - 0 1", 5);
    EXPECT_EQ(mated.best.from, NoSquare);
    EXPECT_EQ(mated.score, mated_in(0));
    const Result stalemate = search_depth("7k/5Q2/6K1/8/8/8/8/8 b - - 0 1", 5);
    EXPECT_EQ(stalemate.best.from, NoSquare);
    EXPECT_EQ(stalemate.score, 0);
}

TEST(Search, WinsMaterial) {
    const Result fork = search_depth(KnightFork, 6);
    EXPECT_EQ(to_uci(fork.best), "e4d6");
    EXPECT_GT(fork.score, 200);
    const Result skewer = search_depth(Skewer, 6);
    EXPECT_EQ(to_uci(skewer.best), "h4h5");
    EXPECT_GT(skewer.score, 500);
}

TEST(Search, QuiescenceAvoidsTheHorizonEffect) {
    // White can take a pawn with the queen, but it is defended. At depth 1
    // without quiescence the capture looks like +1 pawn; with it, it loses the queen.
    const std::string_view f = "4k3/8/2p5/3p4/8/8/3Q4/4K3 w - - 0 1";
    Options blind;
    blind.features.quiescence = false;
    EXPECT_EQ(to_uci(search_depth(f, 1, blind).best), "d2d5");
    EXPECT_NE(to_uci(search_depth(f, 1).best), "d2d5");
}

TEST(Search, PvStartsWithBestMoveAndIsLegal) {
    const Result r = search_depth(Middlegame, 6);
    ASSERT_FALSE(r.pv.empty());
    EXPECT_EQ(r.pv.front(), r.best);
    Position p = fen(Middlegame);
    for (const Move& m : r.pv) {
        ASSERT_TRUE(is_legal(p, m)) << to_uci(m);
        p.make_move(m);
    }
    EXPECT_EQ(r.depth, 6);
}

// ---------------------------------------------------------------------------
// Search: determinism and the feature switches
// ---------------------------------------------------------------------------

TEST(Search, SingleThreadedNodeCountsAreDeterministic) {
    const Result a = search_depth(Middlegame, 7);
    const Result b = search_depth(Middlegame, 7);
    EXPECT_EQ(a.nodes, b.nodes);
    EXPECT_EQ(a.best, b.best);
    EXPECT_EQ(a.score, b.score);

    // The same Search object, after new_game(), repeats itself too.
    Search s;
    Limits limits;
    limits.depth = 7;
    const auto first = s.go(fen(Middlegame), {}, limits);
    s.new_game();
    const auto second = s.go(fen(Middlegame), {}, limits);
    EXPECT_EQ(first.nodes, a.nodes);
    EXPECT_EQ(second.nodes, a.nodes);
}

namespace {
std::uint64_t nodes_with(void (*change)(Features&), int depth = 7) {
    Options o;
    change(o.features);
    std::uint64_t total = 0;
    for (const auto f : {Middlegame, KnightFork, MateIn3b}) total += search_depth(f, depth, o).nodes;
    return total;
}
}  // namespace

TEST(Search, EveryFeatureSavesNodes) {
    const std::uint64_t all = nodes_with([](Features&) {});
    const std::uint64_t no_tt = nodes_with([](Features& f) { f.transposition_table = false; });
    const std::uint64_t no_nmp = nodes_with([](Features& f) { f.null_move = false; });
    const std::uint64_t no_lmr = nodes_with([](Features& f) { f.late_move_reductions = false; });
    const std::uint64_t no_ordering = nodes_with([](Features& f) { f.mvv_lva = f.killers = f.history = false; });
    std::cout << "nodes to depth 7 (3 positions): all " << all << ", no TT " << no_tt << ", no null move " << no_nmp
              << ", no LMR " << no_lmr << ", no ordering " << no_ordering << '\n';
    EXPECT_LT(all, no_tt);
    EXPECT_LT(all, no_nmp);
    EXPECT_LT(all, no_lmr);
    EXPECT_LT(all, no_ordering);
}

TEST(Search, PlainAlphaBetaFindsTheSameMates) {
    Options plain;
    plain.features = {.transposition_table = false, .quiescence = true, .pvs = false, .mvv_lva = false,
                      .killers = false, .history = false, .null_move = false, .late_move_reductions = false};
    EXPECT_EQ(search_depth(MateIn2, 4, plain).score, mate_in(3));
    EXPECT_EQ(search_depth(MateIn3b, 6, plain).score, mate_in(5));
}

TEST(Search, InfoIsReportedForEveryDepth) {
    Search s;
    Limits limits;
    limits.depth = 5;
    std::vector<int> depths;
    s.go(fen(Middlegame), {}, limits, [&](const Info& i) {
        depths.push_back(i.depth);
        EXPECT_FALSE(i.pv.empty());
        EXPECT_GT(i.nodes, 0u);
    });
    EXPECT_EQ(depths, (std::vector<int>{1, 2, 3, 4, 5}));
}

TEST(Search, FindsAPerpetualCheck) {
    // White is a rook and a queen down, but Qe8+ Kh7 Qh5+ Kg8 Qe8+ ... repeats
    // forever: a draw, which the search sees through repetition detection.
    const Result r = search_depth("6k1/6p1/8/8/8/8/qr6/4Q2K w - - 0 1", 8);
    EXPECT_EQ(to_uci(r.best), "e1e8");
    EXPECT_EQ(r.score, 0);
}

// ---------------------------------------------------------------------------
// Lazy SMP
// ---------------------------------------------------------------------------

TEST(LazySmp, FindsTheSameMates) {
    Options smp;
    smp.threads = 4;
    for (const auto f : {MateIn1, MateIn2, MateIn2Black, MateIn3, MateIn3b}) {
        const Result single = search_depth(f, 8);
        const Result multi = search_depth(f, 8, smp);
        EXPECT_EQ(multi.score, single.score) << f;
    }
    EXPECT_EQ(to_uci(search_depth(MateIn2, 8, smp).best), "a1a6");
}

TEST(LazySmp, HelpersSearchToo) {
    Options smp;
    smp.threads = 4;
    Search s(smp);
    Limits limits;
    limits.movetime = 300ms;
    const Result r = s.go(fen(Middlegame), {}, limits);
    EXPECT_GT(r.depth, 3);
    const Position p = fen(Middlegame);
    EXPECT_TRUE(is_legal(p, r.best));
    // Four threads for 300 ms visit far more nodes than one thread's depth-4 search.
    EXPECT_GT(r.nodes, search_depth(Middlegame, 4).nodes);
}

// ---------------------------------------------------------------------------
// Time management
// ---------------------------------------------------------------------------

TEST(Time, PlanTime) {
    Limits movetime;
    movetime.movetime = 1000ms;
    EXPECT_EQ(plan_time(movetime, Color::White, 10ms).hard, 990ms);

    Limits clock;
    clock.wtime = 60'000ms;
    clock.btime = 1'000ms;
    clock.winc = 1'000ms;
    const TimeBudget white = plan_time(clock, Color::White, 10ms);
    const TimeBudget black = plan_time(clock, Color::Black, 10ms);
    EXPECT_GT(white.soft, 1'000ms);       // about a 30th of the clock plus the increment
    EXPECT_LT(white.soft, 5'000ms);
    EXPECT_LE(white.soft, white.hard);
    EXPECT_LE(white.hard, 30'000ms);      // never more than half the clock
    EXPECT_LE(black.hard, 500ms);         // black is short of time
    EXPECT_GE(black.soft, 1ms);

    Limits none;
    none.depth = 5;
    EXPECT_EQ(plan_time(none, Color::White).hard, Millis::max());
}

TEST(Time, MovetimeIsRespected) {
    Search s;
    Limits limits;
    limits.movetime = 200ms;
    const auto start = std::chrono::steady_clock::now();
    const Result r = s.go(Position::start(), {}, limits);
    const auto took = std::chrono::steady_clock::now() - start;
    EXPECT_LT(took, 400ms);
    EXPECT_GT(took, 100ms);
    EXPECT_GT(r.depth, 2);
}

TEST(Time, ClockIsRespected) {
    Search s;
    Limits limits;
    limits.wtime = 1'000ms;
    limits.btime = 1'000ms;
    const auto start = std::chrono::steady_clock::now();
    s.go(fen(Middlegame), {}, limits);
    EXPECT_LT(std::chrono::steady_clock::now() - start, 600ms);  // hard limit: half the clock at most
}

TEST(Time, StopEndsAnInfiniteSearch) {
    Search s;
    Limits limits;
    limits.infinite = true;
    Result r;
    std::jthread searcher([&] { r = s.go(fen(Middlegame), {}, limits); });
    std::this_thread::sleep_for(100ms);
    const auto start = std::chrono::steady_clock::now();
    s.stop();
    searcher.join();
    EXPECT_LT(std::chrono::steady_clock::now() - start, 200ms);
    EXPECT_NE(r.best.from, NoSquare);
}

TEST(Time, NodeLimit) {
    Search s;
    Limits limits;
    limits.nodes = 20'000;
    const Result r = s.go(fen(Middlegame), {}, limits);
    EXPECT_LT(r.nodes, 20'000u + 4096u);  // checked every 2048 nodes
    EXPECT_NE(r.best.from, NoSquare);
}

// ---------------------------------------------------------------------------
// UCI server
// ---------------------------------------------------------------------------

namespace {

// Collects the server's output; lets a test wait for a line.
class Transcript {
public:
    UciServer::Output sink() {
        return [this](std::string_view line) {
            std::lock_guard lock(mutex_);
            lines_.emplace_back(line);
            cv_.notify_all();
        };
    }
    // Waits until a line starting with `prefix` appears after line `from`; returns it.
    std::string wait_for(std::string_view prefix, std::size_t from = 0, std::chrono::milliseconds timeout = 10s) {
        std::unique_lock lock(mutex_);
        std::string found;
        cv_.wait_for(lock, timeout, [&] {
            for (std::size_t i = from; i < lines_.size(); ++i)
                if (lines_[i].starts_with(prefix)) return found = lines_[i], true;
            return false;
        });
        return found;
    }
    std::size_t size() {
        std::lock_guard lock(mutex_);
        return lines_.size();
    }
    std::vector<std::string> lines() {
        std::lock_guard lock(mutex_);
        return lines_;
    }

private:
    std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<std::string> lines_;
};

bool contains_line(const std::vector<std::string>& lines, std::string_view prefix) {
    return std::ranges::any_of(lines, [&](const std::string& l) { return l.starts_with(prefix); });
}

}  // namespace

TEST(Uci, Handshake) {
    Transcript t;
    UciServer server(t.sink());
    EXPECT_TRUE(server.handle("uci"));
    const auto lines = t.lines();
    ASSERT_FALSE(lines.empty());
    EXPECT_TRUE(lines.front().starts_with("id name "));
    EXPECT_TRUE(contains_line(lines, "id author "));
    EXPECT_TRUE(contains_line(lines, "option name Hash type spin"));
    EXPECT_TRUE(contains_line(lines, "option name Threads type spin"));
    EXPECT_EQ(lines.back(), "uciok");
    server.handle("isready");
    EXPECT_EQ(t.lines().back(), "readyok");
}

TEST(Uci, PositionWithMoves) {
    Transcript t;
    UciServer server(t.sink());
    server.handle("position startpos moves e2e4 e7e5 g1f3");
    EXPECT_EQ(server.position().fen(), "rnbqkbnr/pppp1ppp/8/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R b KQkq - 1 2");
    server.handle("position fen 6k1/5ppp/8/8/8/8/5PPP/3R2K1 w - - 0 1 moves d1d8");
    EXPECT_TRUE(server.position().in_check());
    server.handle("position fen not a fen");
    EXPECT_TRUE(t.wait_for("info string bad fen").size() > 0);
}

TEST(Uci, GoDepthReportsInfoThenBestmove) {
    Transcript t;
    UciServer server(t.sink());
    server.handle("ucinewgame");
    server.handle("position fen 6k1/5ppp/8/8/8/8/5PPP/3R2K1 w - - 0 1");
    server.handle("go depth 3");
    EXPECT_EQ(t.wait_for("bestmove"), "bestmove d1d8");
    const auto lines = t.lines();
    EXPECT_TRUE(contains_line(lines, "info depth 1 "));
    const auto info = std::ranges::find_if(lines, [](const std::string& l) { return l.find("score mate 1") != std::string::npos; });
    ASSERT_NE(info, lines.end());
    EXPECT_NE(info->find(" pv d1d8"), std::string::npos);
    EXPECT_NE(info->find(" nodes "), std::string::npos);
    EXPECT_NE(info->find(" nps "), std::string::npos);
}

TEST(Uci, StopEndsGoInfinite) {
    Transcript t;
    UciServer server(t.sink());
    server.handle("position startpos");
    server.handle("go infinite");
    std::this_thread::sleep_for(150ms);
    EXPECT_EQ(t.wait_for("bestmove", 0, 0ms), "") << "no bestmove before stop";
    server.handle("isready");  // answered while searching
    EXPECT_EQ(t.wait_for("readyok", 0, 1s), "readyok");
    server.handle("stop");
    EXPECT_TRUE(t.wait_for("bestmove", 0, 1s).starts_with("bestmove "));
}

TEST(Uci, StopRightAfterGoIsNotLost) {
    Transcript t;
    UciServer server(t.sink());
    server.handle("position startpos");
    for (int i = 0; i < 20; ++i) {
        const auto from = t.size();
        server.handle("go infinite");
        server.handle("stop");  // may arrive before the search thread even started
        EXPECT_FALSE(t.wait_for("bestmove", from, 2s).empty()) << i;
    }
}

TEST(Uci, OptionsAndQuit) {
    Transcript t;
    UciServer server(t.sink());
    server.handle("setoption name Hash value 32");
    server.handle("setoption name Threads value 2");
    server.handle("setoption name NullMove value false");
    server.handle("setoption name Skill Level value 0");  // depth 1
    server.handle("position startpos");
    server.handle("go movetime 2000");
    EXPECT_TRUE(t.wait_for("bestmove", 0, 1s).starts_with("bestmove "));  // depth 1: fast
    EXPECT_FALSE(contains_line(t.lines(), "info depth 2 "));
    server.handle("setoption name Bogus value 1");
    EXPECT_FALSE(t.wait_for("info string unknown option").empty());
    EXPECT_FALSE(server.handle("quit"));
}

TEST(Uci, Mated) {
    Transcript t;
    UciServer server(t.sink());
    server.handle("position fen R5k1/5ppp/8/8/8/8/5PPP/6K1 b - - 0 1");
    server.handle("go depth 5");
    EXPECT_EQ(t.wait_for("bestmove"), "bestmove (none)");
}

#ifdef CHESSCPP_ENGINE_EXE
// The real program, driven by the track 4 client: proves the protocol works
// over pipes with a real GUI-side implementation.
TEST(Uci, ChesscppEngineWorksWithUciEngine) {
    auto engine = UciEngine::start({.exe = CHESSCPP_ENGINE_EXE});
    ASSERT_TRUE(engine.has_value()) << engine.error();
    EXPECT_EQ((*engine)->name(), "ChessCpp 0.9");
    const SearchResult r = (*engine)->search({.fen = std::string(MateIn2), .movetime = 300ms}).get();
    EXPECT_EQ(r.bestmove, "a1a6");
    ASSERT_TRUE(r.score().has_value());
    EXPECT_EQ(*r.score(), Score::mate(2));
}
#endif
