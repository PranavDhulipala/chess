/**
 * @file nnue_train_tests.cpp
 * @brief The NNUE trainer: the hand-written gradient against finite
 *        differences, Adam against a hand computation, overfitting a few
 *        positions, quantization and the weights file, the .cctd file,
 *        byte-identical results for any thread count, and a trained network
 *        that the engine loads and that scores material sensibly.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <set>
#include <string_view>
#include <vector>

#include "core/position.hpp"
#include "nnue/evaluator.hpp"
#include "nnue/features.hpp"
#include "nnue/network.hpp"
#include "nnue/train/adam.hpp"
#include "nnue/train/backprop.hpp"
#include "nnue/train/data_file.hpp"
#include "nnue/train/dense.hpp"
#include "nnue/train/float_network.hpp"
#include "nnue/train/labels.hpp"
#include "nnue/train/positions.hpp"
#include "nnue/train/quantize.hpp"
#include "nnue/train/random.hpp"
#include "nnue/train/trainer.hpp"
#include "search/nnue_evaluator.hpp"

#if defined(CHESS_HAS_CUDA_TRAINER)
#include "nnue/train/gpu_trainer.hpp"
#endif

namespace {

using namespace chess;
using namespace chess::nnue;
using namespace chess::nnue::train;

Position fen(std::string_view f) {
    auto p = Position::from_fen(f);
    EXPECT_TRUE(p.has_value()) << f;
    return *p;
}

// Labelled records from seeded random games (the trainer's own pipeline).
std::vector<Record> labelled(std::size_t count, std::uint64_t seed) {
    Rng rng(seed);
    std::vector<Record> out;
    for (const Position& pos : random_positions(count, rng)) out.push_back(make_record(pos, material_pst_eval(pos)));
    return out;
}

std::vector<Sample> samples_of(const std::vector<Record>& records) {
    std::vector<Sample> out;
    for (const Record& r : records) out.push_back(record_sample(r));
    return out;
}

// ---------------------------------------------------------------------------
// Random numbers
// ---------------------------------------------------------------------------

TEST(NnueTrainRandom, IsSplitmix64) {
    Rng rng(0);
    EXPECT_EQ(rng.next(), 0xE220A8397B1DCDAFULL);  // the published first output for seed 0
    EXPECT_EQ(rng.next(), 0x6E789E6AA1B965F4ULL);
}

TEST(NnueTrainRandom, NormalHasTheRightMoments) {
    Rng rng(3);
    double sum = 0, sq = 0;
    constexpr int N = 200000;
    for (int i = 0; i < N; ++i) {
        const double x = rng.normal(1.0, 2.0);
        sum += x;
        sq += x * x;
    }
    const double mean = sum / N;
    EXPECT_NEAR(mean, 1.0, 0.02);
    EXPECT_NEAR(std::sqrt(sq / N - mean * mean), 2.0, 0.02);
}

TEST(NnueTrainRandom, ShuffleIsAPermutation) {
    std::vector<int> v(100);
    for (int i = 0; i < 100; ++i) v[static_cast<std::size_t>(i)] = i;
    Rng rng(9);
    rng.shuffle(std::span<int>(v));
    std::set<int> seen(v.begin(), v.end());
    EXPECT_EQ(seen.size(), 100u);
    EXPECT_NE(v[0] + v[1] * 100, 0 + 1 * 100);  // it did move things
}

// ---------------------------------------------------------------------------
// The dense layer alone (reusable outside NNUE)
// ---------------------------------------------------------------------------

TEST(NnueTrainDense, ForwardAndBackwardByHand) {
    // W = [[1, 2], [3, -1], [0, 0.5]], b = [0.5, 0, -1], x = [2, -1].
    const double w[] = {1, 2, 3, -1, 0, 0.5};
    const double b[] = {0.5, 0, -1};
    const double x[] = {2, -1};
    double y[3];
    dense_forward(w, b, x, y, 3, 2);
    EXPECT_DOUBLE_EQ(y[0], 0.5 + 2 - 2);
    EXPECT_DOUBLE_EQ(y[1], 6 + 1);
    EXPECT_DOUBLE_EQ(y[2], -1 - 0.5);

    const double dy[] = {1, 0, -2};
    double gw[6] = {}, gb[3] = {}, dx[2];
    dense_backward(w, x, dy, gw, gb, dx, 3, 2);
    // gW = dy x^T, gb = dy, dx = W^T dy.
    const double expect_gw[] = {2, -1, 0, 0, -4, 2};
    for (int i = 0; i < 6; ++i) EXPECT_DOUBLE_EQ(gw[i], expect_gw[i]);
    EXPECT_DOUBLE_EQ(gb[0], 1);
    EXPECT_DOUBLE_EQ(gb[2], -2);
    EXPECT_DOUBLE_EQ(dx[0], 1 * 1 + 0 * 3 + -2 * 0);
    EXPECT_DOUBLE_EQ(dx[1], 1 * 2 + 0 * -1 + -2 * 0.5);

    const double z[] = {-0.5, 0.25, 1.5};
    double a[3], dz[3];
    const double da[] = {1, 1, 1};
    clipped_relu_forward(z, a, 3);
    clipped_relu_backward(z, da, dz, 3);
    EXPECT_EQ(a[0], 0);
    EXPECT_EQ(a[1], 0.25);
    EXPECT_EQ(a[2], 1);
    EXPECT_EQ(dz[0], 0);
    EXPECT_EQ(dz[1], 1);
    EXPECT_EQ(dz[2], 0);
}

// ---------------------------------------------------------------------------
// The gradient
// ---------------------------------------------------------------------------

// Central finite difference of the batch loss with respect to one parameter:
// (L(p + eps) - L(p - eps)) / (2 eps), error O(eps^2).
double numeric_gradient(FloatNetwork<double>& net, std::size_t index, std::span<const Sample> batch, double eps) {
    const double saved = net.params[index];
    net.params[index] = saved + eps;
    const double up = batch_loss(net, batch);
    net.params[index] = saved - eps;
    const double down = batch_loss(net, batch);
    net.params[index] = saved;
    return (up - down) / (2 * eps);
}

TEST(NnueTrainGrad, MatchesFiniteDifferences) {
    const std::vector<Sample> batch = samples_of(labelled(16, 11));
    FloatNetwork<double> net = initial_network<double>(5);
    // Non-zero biases, so their gradients are tested away from the initial values too.
    Rng rng(17);
    for (double& b : net.tensor(Tensor::b1)) b = rng.normal(0.0, 0.3);
    net.tensor(Tensor::b2)[0] = 0.1;

    std::vector<double> grads;
    loss_and_gradients(net, std::span<const Sample>(batch), grads);

    // Which entries to check: all of the small tensors; a sample of W1; and
    // for W0, entries of rows that are active in the batch, from both
    // perspectives (rows of inactive features are checked in the next test).
    std::vector<std::size_t> indices;
    for (Tensor t : {Tensor::b0, Tensor::b1, Tensor::w2, Tensor::b2})
        for (std::size_t i = 0; i < info(t).size; ++i) indices.push_back(info(t).offset + i);
    for (int k = 0; k < 300; ++k) indices.push_back(info(Tensor::W1).offset + rng.below(info(Tensor::W1).size));
    for (std::size_t s = 0; s < 4; ++s)
        for (int k = 0; k < batch[s].count; k += 3)
            for (std::uint16_t f : {batch[s].stm[static_cast<std::size_t>(k)], batch[s].nstm[static_cast<std::size_t>(k)]})
                for (int c = 0; c < 4; ++c) indices.push_back(std::size_t{f} * Hidden + rng.below(Hidden));

    int checked = 0, nonzero = 0;
    for (std::size_t index : indices) {
        const double analytic = grads[index];
        const double numeric = numeric_gradient(net, index, batch, 1e-6);
        // Truncation (~eps^2) and rounding (~1e-16 * L / eps) errors are both
        // around 1e-12 here; gradients are 1e-6 .. 1e-2.
        EXPECT_NEAR(analytic, numeric, 1e-9 + 1e-5 * std::abs(numeric)) << "parameter " << index;
        ++checked;
        nonzero += analytic != 0;
    }
    EXPECT_GT(checked, 800);
    EXPECT_GT(nonzero, checked / 2);  // the check is not vacuous
}

TEST(NnueTrainGrad, InactiveFeatureRowsHaveZeroGradient) {
    const std::vector<Sample> batch = samples_of(labelled(8, 12));
    const FloatNetwork<double> net = initial_network<double>(6);
    std::vector<double> grads;
    loss_and_gradients(net, std::span<const Sample>(batch), grads);
    std::vector<bool> active(Inputs, false);
    for (const Sample& s : batch)
        for (int k = 0; k < s.count; ++k) {
            active[s.stm[static_cast<std::size_t>(k)]] = true;
            active[s.nstm[static_cast<std::size_t>(k)]] = true;
        }
    int inactive = 0;
    for (int f = 0; f < Inputs; ++f) {
        if (active[static_cast<std::size_t>(f)]) continue;
        ++inactive;
        for (int i = 0; i < Hidden; ++i) ASSERT_EQ(grads[static_cast<std::size_t>(f) * Hidden + static_cast<std::size_t>(i)], 0.0);
    }
    EXPECT_GT(inactive, 100);
}

TEST(NnueTrainGrad, ShardedSumMatchesOnePass) {
    // The CPU trainer's 8-shard gradient equals the one-pass gradient up to
    // float summation order.
    const std::vector<Sample> batch = samples_of(labelled(64, 13));
    const FloatNetwork<float> net = initial_network<float>(7);
    std::vector<float> one_pass;
    const double loss = loss_and_gradients(net, std::span<const Sample>(batch), one_pass);
    CpuTrainer trainer(net, AdamOptions{}, 3);
    EXPECT_NEAR(trainer.step(batch), loss, 1e-6);
    const auto& sharded = trainer.last_gradient();
    for (std::size_t i = 0; i < ParameterCount; ++i)
        ASSERT_NEAR(sharded[i], one_pass[i], 1e-6f + 1e-4f * std::abs(one_pass[i])) << i;
}

// ---------------------------------------------------------------------------
// Adam
// ---------------------------------------------------------------------------

TEST(NnueTrainAdam, MatchesHandComputedUpdate) {
    Adam adam(2, AdamOptions{.lr = 0.1f, .beta1 = 0.9f, .beta2 = 0.999f, .eps = 1e-8f});
    std::vector<float> p{1.0f, -2.0f};

    // Step 1, g = (0.5, -0.1):
    //   m = 0.1 g = (0.05, -0.01),  v = 0.001 g^2 = (0.00025, 0.00001)
    //   m_hat = m / 0.1 = g,  v_hat = v / 0.001 = g^2
    //   p -= 0.1 * g / (|g| + 1e-8)  ->  about (0.9, -1.9)
    adam.step(p, std::vector<float>{0.5f, -0.1f});
    EXPECT_NEAR(p[0], 1.0 - 0.1 * 0.5 / (0.5 + 1e-8), 1e-6);
    EXPECT_NEAR(p[1], -2.0 + 0.1 * 0.1 / (0.1 + 1e-8), 1e-6);

    // Step 2, g = (0.1, 0.2):
    //   m = 0.9 m + 0.1 g        = (0.055, 0.011)
    //   v = 0.999 v + 0.001 g^2  = (0.00025975, 0.00004999)
    //   m_hat = m / (1 - 0.81)   = m / 0.19
    //   v_hat = v / (1 - 0.998001) = v / 0.001999
    const double m0 = 0.055, m1 = 0.011;
    const double v0 = 0.999 * 0.00025 + 0.001 * 0.01, v1 = 0.999 * 0.00001 + 0.001 * 0.04;
    const double step0 = 0.1 * (m0 / 0.19) / (std::sqrt(v0 / 0.001999) + 1e-8);
    const double step1 = 0.1 * (m1 / 0.19) / (std::sqrt(v1 / 0.001999) + 1e-8);
    const double p0 = 1.0 - 0.1 * 0.5 / (0.5 + 1e-8), p1 = -2.0 + 0.1 * 0.1 / (0.1 + 1e-8);
    adam.step(p, std::vector<float>{0.1f, 0.2f});
    EXPECT_NEAR(p[0], p0 - step0, 1e-6);
    EXPECT_NEAR(p[1], p1 - step1, 1e-6);
    EXPECT_EQ(adam.steps(), 2);
}

// ---------------------------------------------------------------------------
// Learning
// ---------------------------------------------------------------------------

TEST(NnueTrainOverfit, TinyBatch) {
    // A handful of positions, the full batch every step: the network must be
    // able to fit them almost exactly.
    const std::vector<Sample> batch = samples_of(labelled(8, 21));
    CpuTrainer trainer(initial_network<float>(2), AdamOptions{.lr = 2e-3f}, 1);
    double first = 0, last = 0;
    for (int step = 0; step < 500; ++step) {
        last = trainer.step(batch);
        if (step == 0) first = last;
    }
    EXPECT_GT(first, 1e-3);
    EXPECT_LT(batch_loss(trainer.network(), std::span<const Sample>(batch)), 1e-5);
}

TEST(NnueTrainClamp, KeepsLayerWeightsQuantizable) {
    FloatNetwork<float> net = initial_network<float>(1);
    net.tensor(Tensor::W1)[0] = 5.0f;
    net.tensor(Tensor::w2)[3] = -5.0f;
    net.tensor(Tensor::W0)[0] = 5.0f;
    clamp_for_quantization(net);
    EXPECT_FLOAT_EQ(net.tensor(Tensor::W1)[0], 127.0f / 64);
    EXPECT_FLOAT_EQ(net.tensor(Tensor::w2)[3], -127.0f / 64);
    EXPECT_EQ(net.tensor(Tensor::W0)[0], 5.0f);  // W0 is never clamped
}

// One trained network shared by the tests below (training takes a moment).
class Trained : public ::testing::Test {
protected:
    static void SetUpTestSuite() {
        data_ = new std::vector<Record>(labelled(20000, 1));
        CpuTrainer trainer(initial_network<float>(1), AdamOptions{}, 4);
        history_ = new std::vector<double>(train_epochs(trainer, *data_, TrainOptions{.epochs = 4, .batch = 256, .seed = 1}));
        net_ = new FloatNetwork<float>(trainer.network());
    }
    static void TearDownTestSuite() {
        delete data_;
        delete history_;
        delete net_;
    }
    static std::vector<Record>* data_;
    static std::vector<double>* history_;
    static FloatNetwork<float>* net_;
};
std::vector<Record>* Trained::data_ = nullptr;
std::vector<double>* Trained::history_ = nullptr;
FloatNetwork<float>* Trained::net_ = nullptr;

TEST_F(Trained, LossGoesDown) {
    ASSERT_EQ(history_->size(), 4u);
    EXPECT_LT(history_->back(), history_->front());
    EXPECT_LT(history_->back(), 0.01);
}

TEST_F(Trained, ExportRoundTripIsBitExact) {
    const std::unique_ptr<Network> q = quantize(*net_);
    const std::vector<std::byte> bytes = serialize(*q);
    auto loaded = parse_network(bytes);
    ASSERT_TRUE(loaded.has_value());
    EXPECT_TRUE(**loaded == *q);
    EXPECT_EQ(serialize(**loaded), bytes);
}

TEST_F(Trained, QuantizedNetworkMatchesTheFloatNetwork) {
    auto loaded = parse_network(serialize(*quantize(*net_)));
    ASSERT_TRUE(loaded.has_value());
    std::vector<Evaluator> evaluators;
    for (Backend b : available_backends()) evaluators.emplace_back(*loaded, b);
    double total = 0, worst = 0;
    std::vector<Sample> samples;
    for (std::size_t i = 0; i < 500; ++i) {
        const Record& r = (*data_)[i * 37];
        const auto pos = record_position(r);
        ASSERT_TRUE(pos.has_value());
        const std::int32_t raw = evaluators.front().evaluate_raw(*pos);
        for (const auto& e : evaluators) ASSERT_EQ(e.evaluate_raw(*pos), raw) << to_string(e.backend());
        const Sample s = record_sample(r);
        samples.push_back(s);
        const double error = std::abs(forward(*net_, s) * OutputScale - to_centipawns(raw));
        total += error;
        worst = std::max(worst, error);
    }
    // Rounding W0 and the activations to 1/127, W1 and w2 to 1/64, and the
    // >> 6 (a floor) each cost a few cp: about 16 cp on average for this short
    // run, 11 cp for the full default run.
    EXPECT_LT(total / 500, 20.0);
    EXPECT_LT(worst, 80.0);
    EXPECT_LT(max_accumulator(**loaded, samples), 32767);  // no int16 wrap-around
}

TEST_F(Trained, EngineLoadsItAndScoresMaterial) {
    const auto path = std::filesystem::temp_directory_path() / "chess_nnue_train_test.nnue";
    ASSERT_TRUE(save_network(*quantize(*net_), path));
    auto loaded = load_network(path);
    std::filesystem::remove(path);
    ASSERT_TRUE(loaded.has_value()) << to_string(loaded.error());
    search::NnueEvaluator eval(*loaded);

    // White is a queen up: clearly good for White, from either side's view.
    EXPECT_GT(eval.evaluate(fen("rnb1kbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1")), 300);
    EXPECT_LT(eval.evaluate(fen("rnb1kbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR b KQkq - 0 1")), -300);
    EXPECT_LT(eval.evaluate(fen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNB1KBNR w KQkq - 0 1")), -300);
    // The start position is about level.
    EXPECT_LT(std::abs(eval.evaluate(Position::start())), 100);
}

// ---------------------------------------------------------------------------
// Quantization
// ---------------------------------------------------------------------------

TEST(NnueTrainExport, RoundsHalfToEven) {
    EXPECT_EQ(quantize_value(0.5f, 1, -100, 100), 0);
    EXPECT_EQ(quantize_value(1.5f, 1, -100, 100), 2);
    EXPECT_EQ(quantize_value(2.5f, 1, -100, 100), 2);
    EXPECT_EQ(quantize_value(-0.5f, 1, -100, 100), 0);
    EXPECT_EQ(quantize_value(-1.5f, 1, -100, 100), -2);
    EXPECT_EQ(quantize_value(0.26f, QA, -32768, 32767), 33);  // 33.02
    // Saturates at the type's limits.
    EXPECT_EQ(quantize_value(1000.0f, QA, -32768, 32767), 32767);
    EXPECT_EQ(quantize_value(-3.0f, QB, -128, 127), -128);
}

TEST(NnueTrainExport, UsesTheScalesOfTheIntegerNetwork) {
    FloatNetwork<float> net;
    net.tensor(Tensor::b0)[1] = 0.5f;    // x 127 -> 63.5 -> 64 (half to even)
    net.tensor(Tensor::W0)[300] = -0.25f;  // x 127 -> -31.75 -> -32
    net.tensor(Tensor::W1)[7] = 1.0f;    // x 64
    net.tensor(Tensor::b1)[2] = 0.5f;    // x 127 * 64 = 4064
    net.tensor(Tensor::w2)[5] = -0.75f;  // x 64 = -48
    net.tensor(Tensor::b2)[0] = 1.0f;    // x 8128
    const auto q = quantize(net);
    EXPECT_EQ(q->ft_bias[1], 64);
    EXPECT_EQ(q->ft_weights[300], -32);
    EXPECT_EQ(q->l1_weights[7], 64);
    EXPECT_EQ(q->l1_bias[2], 4064);
    EXPECT_EQ(q->out_weights[5], -48);
    EXPECT_EQ(q->out_bias, 8128);
}

// ---------------------------------------------------------------------------
// The .cctd file
// ---------------------------------------------------------------------------

constexpr std::string_view Kiwipete = "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1";

TEST(NnueTrainData, RecordRoundTripKeepsThePosition) {
    std::vector<Position> positions{Position::start(), fen(Kiwipete),
                                    fen("rnbqkbnr/ppp1p1pp/8/3pPp2/8/8/PPPP1PPP/RNBQKBNR w KQkq f6 0 3"),
                                    fen("8/8/4k3/8/8/3K4/8/8 b - - 0 71")};
    Rng rng(4);
    for (const Position& p : random_positions(300, rng)) positions.push_back(p);
    for (const Position& pos : positions) {
        const Record r = make_record(pos, 123, 1);
        auto back = record_position(r);
        ASSERT_TRUE(back.has_value()) << pos.fen() << ": " << back.error();
        EXPECT_TRUE(back->same_position(pos)) << pos.fen() << " vs " << back->fen();
        EXPECT_EQ(back->fullmove_number(), pos.fullmove_number());
        EXPECT_EQ(make_record(*back, 123, 1), r);
    }
}

TEST(NnueTrainData, FeaturesFromRecordMatchPosition) {
    Rng rng(8);
    for (const Position& pos : random_positions(300, rng)) {
        const Sample s = record_sample(make_record(pos, 50));
        const Sample expected = make_sample(pos, 50);
        ASSERT_EQ(s.count, expected.count);
        for (int k = 0; k < s.count; ++k) {
            ASSERT_EQ(s.stm[static_cast<std::size_t>(k)], expected.stm[static_cast<std::size_t>(k)]);
            ASSERT_EQ(s.nstm[static_cast<std::size_t>(k)], expected.nstm[static_cast<std::size_t>(k)]);
        }
        EXPECT_EQ(s.target, expected.target);
    }
}

TEST(NnueTrainData, FileRoundTrip) {
    const std::vector<Record> records = labelled(500, 3);
    const auto path = std::filesystem::temp_directory_path() / "chess_nnue_train_test.cctd";
    ASSERT_TRUE(write_data(records, path));
    EXPECT_EQ(std::filesystem::file_size(path), DataHeaderBytes + records.size() * RecordBytes);
    auto back = read_data(path);
    std::filesystem::remove(path);
    ASSERT_TRUE(back.has_value()) << to_string(back.error());
    EXPECT_EQ(*back, records);
}

TEST(NnueTrainData, RejectsMalformedFiles) {
    const std::vector<Record> records = labelled(4, 3);
    const std::vector<std::byte> good = serialize_data(records);
    ASSERT_TRUE(parse_data(good).has_value());
    auto with = [&](std::size_t offset, std::uint8_t value) {
        auto b = good;
        b[offset] = static_cast<std::byte>(value);
        return b;
    };
    EXPECT_EQ(parse_data(with(0, 'X')).error(), DataError::BadMagic);
    EXPECT_EQ(parse_data(with(4, 2)).error(), DataError::UnsupportedVersion);
    EXPECT_EQ(parse_data(with(8, 33)).error(), DataError::BadRecordSize);
    EXPECT_EQ(parse_data(with(12, 5)).error(), DataError::Truncated);  // claims 5 records
    EXPECT_EQ(parse_data(with(19, 0xFF)).error(), DataError::Truncated);  // a huge count must not overflow
    auto longer = good;
    longer.push_back(std::byte{0});
    EXPECT_EQ(parse_data(longer).error(), DataError::TrailingBytes);
    EXPECT_EQ(parse_data(std::span(good).first(10)).error(), DataError::Truncated);
    // A record with piece code 12, and one with side to move 2.
    EXPECT_EQ(parse_data(with(DataHeaderBytes + 8, 0x0C)).error(), DataError::BadRecord);
    EXPECT_EQ(parse_data(with(DataHeaderBytes + 27, 2)).error(), DataError::BadRecord);
}

// ---------------------------------------------------------------------------
// Labels
// ---------------------------------------------------------------------------

TEST(NnueTrainLabels, MaterialAndSquares) {
    EXPECT_EQ(material_pst_eval(Position::start()), 0);
    // Symmetric: the same position with colours swapped scores the same for the side to move.
    EXPECT_EQ(material_pst_eval(fen("4k3/8/8/8/3N4/8/8/4K3 w - - 0 1")),
              material_pst_eval(fen("4k3/8/8/3n4/8/8/8/4K3 b - - 0 1")));
    // Knight on d4: 320 + 6 * centre(d4 = 3 + 3) - 20 = 336, kings cancel.
    EXPECT_EQ(material_pst_eval(fen("4k3/8/8/8/3N4/8/8/4K3 w - - 0 1")), 336);
    EXPECT_EQ(material_pst_eval(fen("4k3/8/8/8/3N4/8/8/4K3 b - - 0 1")), -336);
    // A pawn on e2 (+6 for one rank advanced) and one on e7 for Black: equal.
    EXPECT_EQ(material_pst_eval(fen("4k3/4p3/8/8/8/8/4P3/4K3 w - - 0 1")), 0);
}

// ---------------------------------------------------------------------------
// Threads
// ---------------------------------------------------------------------------

TEST(NnueTrainThreads, SameBytesForAnyThreadCount) {
    const std::vector<Record> data = labelled(3000, 2);
    std::vector<std::vector<std::byte>> files;
    std::vector<FloatNetwork<float>> nets;
    for (int threads : {1, 3, 8}) {
        CpuTrainer trainer(initial_network<float>(4), AdamOptions{}, threads);
        train_epochs(trainer, data, TrainOptions{.epochs = 2, .batch = 200, .seed = 5});
        nets.push_back(trainer.network());
        files.push_back(serialize(*quantize(nets.back())));
    }
    EXPECT_TRUE(nets[0] == nets[1]);  // the float weights, bit for bit
    EXPECT_TRUE(nets[0] == nets[2]);
    EXPECT_EQ(files[0], files[1]);
    EXPECT_EQ(files[0], files[2]);
}

// ---------------------------------------------------------------------------
// The GPU trainer (built only with a CUDA compiler; skipped without a device)
// ---------------------------------------------------------------------------

#if defined(CHESS_HAS_CUDA_TRAINER)

#define SKIP_WITHOUT_GPU() \
    if (!cuda::device_available()) GTEST_SKIP() << "built with CUDA, but no CUDA device is visible"

// Element-wise comparison of two gradients, tensor by tensor: the GPU sums in
// another order, so entries agree to float rounding relative to the
// tensor's scale (a tiny entry can be a cancellation of large terms).
void expect_gradients_close(const std::vector<float>& gpu, const std::vector<float>& cpu) {
    for (const TensorInfo& t : Tensors) {
        float scale = 0;
        for (std::size_t i = 0; i < t.size; ++i) scale = std::max(scale, std::abs(cpu[t.offset + i]));
        ASSERT_GT(scale, 0.0f) << t.name;
        for (std::size_t i = 0; i < t.size; ++i)
            ASSERT_NEAR(gpu[t.offset + i], cpu[t.offset + i], 1e-5f * scale + 1e-3f * std::abs(cpu[t.offset + i]))
                << t.name << "[" << i << "]";
    }
}

TEST(NnueTrainCuda, GradientMatchesCpu) {
    SKIP_WITHOUT_GPU();
    const std::vector<Sample> batch = samples_of(labelled(256, 31));
    const FloatNetwork<float> net = initial_network<float>(8);
    std::vector<float> cpu;
    const double loss = loss_and_gradients(net, std::span<const Sample>(batch), cpu);
    for (cuda::Reduction r : {cuda::Reduction::Ordered, cuda::Reduction::Atomic}) {
        GpuTrainer gpu(net, AdamOptions{}, 256, r);
        EXPECT_NEAR(gpu.step(batch), loss, 1e-6 * loss);
        expect_gradients_close(gpu.last_gradient(), cpu);
    }
}

TEST(NnueTrainCuda, StepsMatchCpu) {
    SKIP_WITHOUT_GPU();
    const std::vector<Sample> data = samples_of(labelled(2048, 32));
    CpuTrainer cpu(initial_network<float>(9), AdamOptions{}, 4);
    GpuTrainer gpu(initial_network<float>(9), AdamOptions{}, 256);
    for (int step = 0; step < 20; ++step) {
        const auto batch = std::span<const Sample>(data).subspan(static_cast<std::size_t>(step % 8) * 256, 256);
        const double a = cpu.step(batch), b = gpu.step(batch);
        EXPECT_NEAR(b, a, 1e-3 * a) << "step " << step;
    }
    // After 20 Adam steps the weights still agree closely (Adam can turn a
    // last-bit gradient difference into a +-lr move, so not bit for bit).
    const auto wc = cpu.network(), wg = gpu.network();
    double worst = 0;
    for (std::size_t i = 0; i < ParameterCount; ++i) worst = std::max(worst, double{std::abs(wc.params[i] - wg.params[i])});
    EXPECT_LT(worst, 20 * 2e-3 * 1.01);
}

TEST(NnueTrainCuda, DeterministicModeIsReproducible) {
    SKIP_WITHOUT_GPU();
    const std::vector<Record> data = labelled(3000, 33);
    std::vector<std::vector<std::byte>> files;
    std::vector<FloatNetwork<float>> nets;
    for (int run = 0; run < 2; ++run) {
        GpuTrainer gpu(initial_network<float>(10), AdamOptions{}, 200);
        train_epochs(gpu, data, TrainOptions{.epochs = 2, .batch = 200, .seed = 3});
        nets.push_back(gpu.network());
        files.push_back(serialize(*quantize(nets.back())));
    }
    EXPECT_TRUE(nets[0] == nets[1]);
    EXPECT_EQ(files[0], files[1]);
}

TEST(NnueTrainCuda, RejectsBadBatches) {
    SKIP_WITHOUT_GPU();
    GpuTrainer gpu(initial_network<float>(1), AdamOptions{}, 16);
    const std::vector<Sample> batch = samples_of(labelled(17, 1));
    EXPECT_THROW(gpu.step(batch), std::invalid_argument);
    EXPECT_THROW(gpu.step(std::span<const Sample>()), std::invalid_argument);
}

TEST_F(Trained, GpuTrainingGivesTheSameNetworkAsCpu) {
    SKIP_WITHOUT_GPU();
    // The fixture's recipe, on the GPU.
    GpuTrainer gpu(initial_network<float>(1), AdamOptions{}, 256);
    const auto history = train_epochs(gpu, *data_, TrainOptions{.epochs = 4, .batch = 256, .seed = 1});
    EXPECT_NEAR(history.back(), history_->back(), 0.1 * history_->back());
    const FloatNetwork<float> net = gpu.network();
    double total = 0;
    for (std::size_t i = 0; i < 500; ++i) {
        const Sample s = record_sample((*data_)[i * 37]);
        total += std::abs(forward(net, s) - forward(*net_, s)) * OutputScale;
    }
    // Two trainings that differ only in float rounding: their evaluations
    // differ by much less than either's error against the labels (~30 cp).
    EXPECT_LT(total / 500, 10.0);
}

#endif  // CHESS_HAS_CUDA_TRAINER

}  // namespace
