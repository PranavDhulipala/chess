/**
 * @file nnue_tests.cpp
 * @brief The NNUE evaluator: every backend agrees bit for bit, the weights file
 *        round-trips, and incremental updates match a full refresh.
 *
 * Every backend (scalar, AVX2, batched CPU, CUDA when built) must produce
 * bit-identical outputs; the weights file must round-trip and reject anything
 * malformed; incremental updates must equal a refresh from scratch.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "core/position.hpp"
#include "nnue/batch.hpp"
#include "nnue/evaluator.hpp"
#include "nnue/features.hpp"
#include "nnue/network.hpp"

#if defined(CHESS_HAS_CUDA)
#include "nnue/cuda/cuda_backend.hpp"
#endif

namespace {

using namespace chess;
using namespace chess::nnue;

constexpr std::string_view Kiwipete = "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1";
// White to move can castle both ways, capture en passant (exd6) and promote.
constexpr std::string_view Tricky = "r3k2r/1P4P1/8/3pP3/8/8/1p4p1/R3K2R w KQkq d6 0 1";
constexpr std::string_view Promotions = "n1n5/PPPk4/8/8/8/8/4Kppp/5N1N b - - 0 1";

Position fen(std::string_view f) {
    auto p = Position::from_fen(f);
    EXPECT_TRUE(p.has_value()) << f;
    return *p;
}

// Positions from seeded random games plus a few special ones.
std::vector<Position> sample_positions(int games, std::uint32_t seed = 42) {
    std::vector<Position> out{Position::start(), fen(Kiwipete), fen(Tricky), fen(Promotions)};
    std::mt19937 rng(seed);
    for (int g = 0; g < games; ++g) {
        Position pos = g % 2 == 0 ? Position::start() : fen(Kiwipete);
        for (int ply = 0; ply < 120; ++ply) {
            const auto moves = pos.legal_moves();
            if (moves.empty()) break;
            pos.make_move(moves[rng() % moves.size()]);
            out.push_back(pos);
        }
    }
    return out;
}

// The same position with colors swapped and the board flipped vertically.
Position mirror(const Position& pos) {
    const std::string f = pos.fen();
    std::vector<std::string> fields;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= f.size(); ++i) {
        if (i == f.size() || f[i] == ' ') {
            fields.push_back(f.substr(start, i - start));
            start = i + 1;
        }
    }
    std::vector<std::string> ranks;
    start = 0;
    for (std::size_t i = 0; i <= fields[0].size(); ++i) {
        if (i == fields[0].size() || fields[0][i] == '/') {
            ranks.push_back(fields[0].substr(start, i - start));
            start = i + 1;
        }
    }
    auto swap_case = [](std::string s) {
        for (char& c : s) c = std::isupper(static_cast<unsigned char>(c)) ? static_cast<char>(std::tolower(c)) : static_cast<char>(std::toupper(c));
        return s;
    };
    std::string board;
    for (auto it = ranks.rbegin(); it != ranks.rend(); ++it) board += (board.empty() ? "" : "/") + swap_case(*it);
    const std::string side = fields[1] == "w" ? "b" : "w";
    std::string castling = fields[2] == "-" ? "-" : swap_case(fields[2]);
    std::sort(castling.begin(), castling.end());  // "KQkq" order: uppercase sorts first
    std::string ep = fields[3];
    if (ep != "-") ep[1] = ep[1] == '3' ? '6' : '3';
    return fen(board + " " + side + " " + castling + " " + ep + " " + fields[4] + " " + fields[5]);
}

// ---------------------------------------------------------------------------
// Features
// ---------------------------------------------------------------------------

TEST(NnueFeatures, IndexLayout) {
    const Piece white_pawn{PieceType::Pawn, Color::White};
    const Piece black_king{PieceType::King, Color::Black};
    EXPECT_EQ(feature_index(Color::White, white_pawn, 12), 12);                  // ours, pawn, e2
    EXPECT_EQ(feature_index(Color::White, black_king, 60), (6 + 5) * 64 + 60);    // theirs, king, e8
    // From Black's view the board is flipped and Black's pieces are "ours".
    EXPECT_EQ(feature_index(Color::Black, Piece{PieceType::Pawn, Color::Black}, 52), 12);  // e7 -> e2
    EXPECT_EQ(feature_index(Color::Black, Piece{PieceType::Queen, Color::White}, 3), (6 + 4) * 64 + 59);
    EXPECT_EQ(feature_index(Color::Black, black_king, 63), 5 * 64 + 7);
}

TEST(NnueFeatures, ActiveFeaturesOfStartPosition) {
    const FeatureList white = active_features(Position::start(), Color::White);
    const FeatureList black = active_features(Position::start(), Color::Black);
    EXPECT_EQ(white.size, 32);
    // The start position is symmetric: both sides see the same set of features.
    std::vector<std::uint16_t> w(white.indices.begin(), white.indices.begin() + white.size);
    std::vector<std::uint16_t> b(black.indices.begin(), black.indices.begin() + black.size);
    std::sort(w.begin(), w.end());
    std::sort(b.begin(), b.end());
    EXPECT_EQ(w, b);
}

TEST(NnueFeatures, DirtyPiecesOfSpecialMoves) {
    const Position kiwi = fen(Kiwipete);
    const auto moves = kiwi.legal_moves();
    const auto castle = std::find_if(moves.begin(), moves.end(), [](const Move& m) { return m.flag == MoveFlag::CastleKing; });
    ASSERT_NE(castle, moves.end());
    DirtyPieces d = dirty_pieces(kiwi, *castle);
    EXPECT_EQ(d.n_added, 2);
    EXPECT_EQ(d.n_removed, 2);

    const Position tricky = fen(Tricky);
    for (const Move& m : tricky.legal_moves()) {
        d = dirty_pieces(tricky, m);
        if (m.flag == MoveFlag::EnPassant) {
            EXPECT_EQ(d.n_removed, 2);
            EXPECT_EQ(d.removed[1].square, make_square(3, 4));  // the d5 pawn
        }
        if (m.flag == MoveFlag::Promotion) {
            EXPECT_EQ(d.added[0].piece.type, m.promotion);
        }
    }
}

// ---------------------------------------------------------------------------
// The weights file
// ---------------------------------------------------------------------------

TEST(NnueFile, RoundTripsInMemoryAndOnDisk) {
    const auto net = random_network(7);
    const std::vector<std::byte> bytes = serialize(*net);
    EXPECT_EQ(bytes.size(), HeaderBytes + PayloadBytes);
    const auto parsed = parse_network(bytes);
    ASSERT_TRUE(parsed.has_value()) << to_string(parsed.error());
    EXPECT_TRUE(**parsed == *net);

    const auto path = std::filesystem::temp_directory_path() / "chess_nnue_roundtrip.nnue";
    ASSERT_TRUE(save_network(*net, path));
    const auto loaded = load_network(path);
    std::filesystem::remove(path);
    ASSERT_TRUE(loaded.has_value()) << to_string(loaded.error());
    EXPECT_TRUE(**loaded == *net);
}

TEST(NnueFile, IsLittleEndianWhateverTheHost) {
    auto net = std::make_shared<Network>();
    net->ft_bias[0] = -2;  // 0xFFFE
    net->ft_bias[1] = 0x1234;
    const std::vector<std::byte> bytes = serialize(*net);
    EXPECT_EQ(static_cast<char>(bytes[0]), 'C');
    EXPECT_EQ(static_cast<int>(bytes[4]), 1);  // version 1, low byte first
    EXPECT_EQ(static_cast<int>(bytes[5]), 0);
    EXPECT_EQ(static_cast<int>(bytes[HeaderBytes + 0]), 0xFE);
    EXPECT_EQ(static_cast<int>(bytes[HeaderBytes + 1]), 0xFF);
    EXPECT_EQ(static_cast<int>(bytes[HeaderBytes + 2]), 0x34);
    EXPECT_EQ(static_cast<int>(bytes[HeaderBytes + 3]), 0x12);
    const auto parsed = parse_network(bytes);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ((*parsed)->ft_bias[0], -2);
    EXPECT_EQ((*parsed)->ft_bias[1], 0x1234);
}

TEST(NnueFile, RejectsMalformedFiles) {
    const std::vector<std::byte> good = serialize(*random_network(3));
    auto expect_error = [](std::vector<std::byte> bytes, LoadError want) {
        const auto r = parse_network(bytes);
        ASSERT_FALSE(r.has_value());
        EXPECT_EQ(r.error(), want) << to_string(r.error());
    };

    expect_error({}, LoadError::Truncated);
    auto bad = good;
    bad[0] = std::byte{'X'};
    expect_error(bad, LoadError::BadMagic);
    bad = good;
    bad[4] = std::byte{2};
    expect_error(bad, LoadError::UnsupportedVersion);
    bad = good;
    bad[13] = std::byte{2};  // hidden = 512 (little-endian 00 02 00 00)
    expect_error(bad, LoadError::ShapeMismatch);
    bad = good;
    bad.pop_back();
    expect_error(bad, LoadError::Truncated);
    bad = good;
    bad.push_back(std::byte{0});
    expect_error(bad, LoadError::TrailingBytes);
    bad = good;
    bad[HeaderBytes + 1000] ^= std::byte{0x01};  // one flipped bit in the weights
    expect_error(bad, LoadError::BadChecksum);

    const auto missing = load_network("this/file/does/not/exist.nnue");
    ASSERT_FALSE(missing.has_value());
    EXPECT_EQ(missing.error(), LoadError::CannotOpen);
}

TEST(NnueFile, NetworkArraysAreCacheLineAligned) {
    const auto net = random_network(1);
    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(net->ft_weights.data()) % 64, 0u);
    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(net->l1_weights.data()) % 64, 0u);
}

// ---------------------------------------------------------------------------
// Evaluation: every backend agrees
// ---------------------------------------------------------------------------

TEST(NnueEval, HandComputedNetwork) {
    // ft weights 0, ft bias 64: every activation is 64. Layer 1 weights 1:
    // 512 * 64 = 32768, >> 6 = 512, clipped to 127. Output weights 1: 32 * 127.
    auto net = std::make_shared<Network>();
    net->ft_bias.fill(64);
    net->l1_weights.fill(1);
    net->out_weights.fill(1);
    net->out_bias = 10;
    for (Backend b : available_backends()) {
        const Evaluator eval(net, b);
        EXPECT_EQ(eval.evaluate_raw(Position::start()), 32 * 127 + 10) << to_string(b);
        EXPECT_EQ(eval.evaluate(Position::start()), to_centipawns(32 * 127 + 10)) << to_string(b);
    }
}

TEST(NnueEval, ExtremeWeightsDoNotSaturateDifferently) {
    // Activations at 127 and weights at -128/127: the worst case for the
    // saturating _mm256_maddubs_epi16. The backends must still agree.
    auto net = std::make_shared<Network>();
    net->ft_bias.fill(30000);  // clipped to 127; adding features may wrap int16
    for (std::size_t i = 0; i < net->ft_weights.size(); ++i) net->ft_weights[i] = static_cast<std::int16_t>(i % 2 ? 2000 : -3000);
    for (std::size_t i = 0; i < net->l1_weights.size(); ++i) net->l1_weights[i] = static_cast<std::int8_t>(i % 3 ? -128 : 127);
    net->l1_bias.fill(100000);
    net->out_weights.fill(-128);
    const Evaluator scalar(net, Backend::Scalar);
    for (Backend b : available_backends()) {
        const Evaluator eval(net, b);
        for (const Position& pos : sample_positions(4)) ASSERT_EQ(eval.evaluate_raw(pos), scalar.evaluate_raw(pos)) << to_string(b) << " " << pos.fen();
    }
}

TEST(NnueEval, AllBackendsAgreeOnManyPositions) {
    const auto positions = sample_positions(40);
    ASSERT_GT(positions.size(), 2000u);
    for (std::uint64_t seed : {1u, 2u, 3u}) {
        const auto net = random_network(seed);
        const Evaluator scalar(net, Backend::Scalar);
        std::vector<std::int32_t> expected;
        for (const Position& pos : positions) expected.push_back(scalar.evaluate_raw(pos));
        // The outputs must actually vary, or this test proves nothing.
        EXPECT_GT(std::set<std::int32_t>(expected.begin(), expected.end()).size(), positions.size() / 2);

        for (Backend b : available_backends()) {
            const Evaluator eval(net, b);
            for (std::size_t i = 0; i < positions.size(); ++i)
                ASSERT_EQ(eval.evaluate_raw(positions[i]), expected[i]) << to_string(b) << " " << positions[i].fen();
        }

        PositionBatch batch(positions.size());
        for (const Position& pos : positions) batch.add(pos);
        EXPECT_EQ(evaluate_batch_cpu(*net, batch), expected) << "batched CPU";

#if defined(CHESS_HAS_CUDA)
        if (cuda::device_available()) {
            cuda::Device gpu(net->view());
            std::vector<std::int32_t> out(positions.size());
            gpu.evaluate(batch.indices().data(), batch.capacity(), batch.size(), batch.max_active(), out.data());
            EXPECT_EQ(out, expected) << "CUDA";
        }
#endif
    }
}

TEST(NnueEval, ColorSymmetric) {
    // Features are relative to the side to move, so a position and its mirror
    // image (colors swapped, board flipped) must get exactly the same score.
    const auto net = random_network(11);
    const Evaluator eval(net);
    for (const Position& pos : sample_positions(6)) {
        const Position m = mirror(pos);
        ASSERT_EQ(eval.evaluate_raw(pos), eval.evaluate_raw(m)) << pos.fen() << " vs " << m.fen();
    }
}

TEST(NnueEval, AutoPicksAnAvailableBackend) {
    const Evaluator eval(random_network(1));
    EXPECT_NE(eval.backend(), Backend::Auto);
    EXPECT_TRUE(backend_available(eval.backend()));
    if (backend_available(Backend::Avx2)) {
        EXPECT_EQ(eval.backend(), Backend::Avx2);
    } else {
        EXPECT_THROW(Evaluator(random_network(1), Backend::Avx2), std::invalid_argument);
    }
    EXPECT_THROW(Evaluator(nullptr), std::invalid_argument);
}

// ---------------------------------------------------------------------------
// Incremental updates
// ---------------------------------------------------------------------------

// Walks the game tree to `depth` with do_move/undo_move, pushing and popping
// the evaluator; at every node the incremental accumulators must equal a
// refresh from scratch.
void check_incremental(Evaluator& eval, Position& pos, int depth, int& nodes) {
    Accumulator fresh{};
    eval.refresh(pos, fresh);
    ASSERT_EQ(eval.current().values, fresh.values) << pos.fen();
    ASSERT_EQ(eval.evaluate_incremental_raw(), eval.evaluate_raw(pos)) << pos.fen();
    ++nodes;
    if (depth == 0) return;
    for (const Move& m : pos.legal_moves()) {
        eval.push(pos, m);
        const UndoInfo undo = pos.do_move(m);
        check_incremental(eval, pos, depth - 1, nodes);
        pos.undo_move(m, undo);
        eval.pop();
        if (::testing::Test::HasFatalFailure()) return;
    }
}

TEST(NnueIncremental, MatchesRefreshEverywhereInTheTree) {
    const auto net = random_network(5);
    for (Backend b : available_backends()) {
        Evaluator eval(net, b);
        for (std::string_view f : {StartFen, Kiwipete, Tricky, Promotions}) {
            Position pos = fen(f);
            eval.reset(pos);
            int nodes = 0;
            check_incremental(eval, pos, 2, nodes);
            if (HasFatalFailure()) return;
            EXPECT_EQ(eval.depth(), 1u);
            EXPECT_GT(nodes, 20);
        }
    }
}

TEST(NnueIncremental, LongRandomGame) {
    const auto net = random_network(9);
    Evaluator eval(net);
    Position pos = Position::start();
    eval.reset(pos);
    std::mt19937 rng(1234);
    for (int ply = 0; ply < 200; ++ply) {
        const auto moves = pos.legal_moves();
        if (moves.empty()) break;
        const Move m = moves[rng() % moves.size()];
        eval.push(pos, m);
        pos.make_move(m);
        ASSERT_EQ(eval.evaluate_incremental_raw(), eval.evaluate_raw(pos)) << "ply " << ply << " " << pos.fen();
    }
}

// ---------------------------------------------------------------------------
// The batch
// ---------------------------------------------------------------------------

TEST(NnueBatch, StructureOfArraysLayout) {
    PositionBatch batch(3);
    batch.add(Position::start());
    batch.add(fen("4k3/8/8/8/8/8/8/4K3 w - - 0 1"));
    EXPECT_EQ(batch.size(), 2u);
    EXPECT_EQ(batch.max_active(), 32);
    // Slot 2 of the side to move: present for the start position, padding for K vs K.
    EXPECT_NE(batch.slot(0, 2)[0], PositionBatch::Padding);
    EXPECT_EQ(batch.slot(0, 2)[1], PositionBatch::Padding);
    // Contiguous by position: slot k of position b is at k * capacity + b.
    EXPECT_EQ(&batch.slot(0, 1)[0], batch.indices().data() + 1 * batch.capacity());

    batch.add(Position::start());
    EXPECT_TRUE(batch.full());
    EXPECT_THROW(batch.add(Position::start()), std::length_error);
    batch.clear();
    EXPECT_EQ(batch.size(), 0u);
    EXPECT_TRUE(evaluate_batch_cpu(*random_network(1), batch).empty());
}

// ---------------------------------------------------------------------------
// The CUDA backend (built only with a CUDA compiler: preset linux-gcc-cuda)
// ---------------------------------------------------------------------------

#if defined(CHESS_HAS_CUDA)

std::vector<std::int32_t> scalar_outputs(const std::shared_ptr<Network>& net, const std::vector<Position>& positions) {
    const Evaluator scalar(net, Backend::Scalar);
    std::vector<std::int32_t> out;
    for (const Position& pos : positions) out.push_back(scalar.evaluate_raw(pos));
    return out;
}

TEST(NnueCuda, MatchesScalarOnManyPositions) {
    if (!cuda::device_available()) GTEST_SKIP() << "built with CUDA, but no CUDA device is visible";
    const auto positions = sample_positions(40);  // > 1024: several chunks, so several streams
    ASSERT_GT(positions.size(), 2048u);
    for (std::uint64_t seed : {1u, 2u}) {
        const auto net = random_network(seed);
        const auto expected = scalar_outputs(net, positions);
        PositionBatch batch(positions.size());
        for (const Position& pos : positions) batch.add(pos);
        for (int streams : {1, 3}) {
            cuda::Device gpu(net->view(), streams);
            std::vector<std::int32_t> out(positions.size(), -1);
            gpu.evaluate(batch.indices().data(), batch.capacity(), batch.size(), batch.max_active(), out.data());
            ASSERT_EQ(out, expected) << "seed " << seed << ", " << streams << " stream(s)";
            // A second call reuses the pinned buffers: same answer.
            std::fill(out.begin(), out.end(), -1);
            gpu.evaluate(batch.indices().data(), batch.capacity(), batch.size(), batch.max_active(), out.data());
            ASSERT_EQ(out, expected) << "second call";
        }
    }
}

TEST(NnueCuda, PartlyFilledBatchAndExtremeWeights) {
    if (!cuda::device_available()) GTEST_SKIP() << "built with CUDA, but no CUDA device is visible";
    auto net = std::make_shared<Network>();
    net->ft_bias.fill(30000);
    for (std::size_t i = 0; i < net->ft_weights.size(); ++i) net->ft_weights[i] = static_cast<std::int16_t>(i % 2 ? 2000 : -3000);
    for (std::size_t i = 0; i < net->l1_weights.size(); ++i) net->l1_weights[i] = static_cast<std::int8_t>(i % 3 ? -128 : 127);
    net->out_weights.fill(-128);
    const auto positions = sample_positions(2);
    PositionBatch batch(positions.size() + 100);  // stride (capacity) != count
    for (const Position& pos : positions) batch.add(pos);
    cuda::Device gpu(net->view());
    std::vector<std::int32_t> out(positions.size());
    gpu.evaluate(batch.indices().data(), batch.capacity(), batch.size(), batch.max_active(), out.data());
    EXPECT_EQ(out, scalar_outputs(net, positions));
    gpu.evaluate(batch.indices().data(), batch.capacity(), 0, 0, out.data());  // empty: a no-op
}

#endif  // CHESS_HAS_CUDA

// ---------------------------------------------------------------------------
// The trained network shipped in src/search
// ---------------------------------------------------------------------------

TEST(NnueTrained, LoadsAndKnowsMaterial) {
    const std::filesystem::path path = std::filesystem::path(CHESS_SOURCE_DIR) / "src/search/chess-768.nnue";
    if (!std::filesystem::exists(path)) GTEST_SKIP() << "no trained network at " << path.string();
    const auto net = load_network(path);
    ASSERT_TRUE(net.has_value()) << to_string(net.error());
    const Evaluator eval(*net);
    // White is a queen up: good for White to move, bad for Black to move.
    const Position queen_up = fen("rnb1kbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
    EXPECT_GT(eval.evaluate(queen_up), 300);
    EXPECT_LT(eval.evaluate(fen("rnb1kbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR b KQkq - 0 1")), -300);
    EXPECT_LT(std::abs(eval.evaluate(Position::start())), 100);
}

}  // namespace
