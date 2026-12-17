/**
 * @file quantize.cpp
 * @brief Float -> integer network (the scales are explained in quantize.hpp).
 */
#include "nnue/train/quantize.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>

namespace chess::nnue::train {

std::int64_t quantize_value(float x, int scale, std::int64_t lo, std::int64_t hi) {
    // nearbyint rounds in the current rounding mode, round-to-nearest-even by
    // default: 0.5 -> 0, 1.5 -> 2, 2.5 -> 2. std::round would go away from
    // zero instead (2.5 -> 3): a bias of half a step on every tie.
    const float scaled = x * static_cast<float>(scale);
    const double r = std::nearbyint(static_cast<double>(scaled));
    return static_cast<std::int64_t>(std::clamp(r, static_cast<double>(lo), static_cast<double>(hi)));
}

namespace {

template <class Int, std::size_t N>
void quantize_into(std::span<const float> from, int scale, std::array<Int, N>& to) {
    // Int is std::int8_t or std::int16_t, a number; clang-tidy sees only signed char.
    constexpr auto lo = static_cast<std::int64_t>(std::numeric_limits<Int>::min());  // NOLINT(bugprone-signed-char-misuse)
    constexpr auto hi = static_cast<std::int64_t>(std::numeric_limits<Int>::max());
    for (std::size_t i = 0; i < N; ++i) to[i] = static_cast<Int>(quantize_value(from[i], scale, lo, hi));
}

}  // namespace

std::unique_ptr<Network> quantize(const FloatNetwork<float>& net) {
    auto q = std::make_unique<Network>();
    quantize_into(net.tensor(Tensor::b0), QA, q->ft_bias);
    quantize_into(net.tensor(Tensor::W0), QA, q->ft_weights);  // both [768][256], feature-major
    quantize_into(net.tensor(Tensor::b1), QA * QB, q->l1_bias);
    quantize_into(net.tensor(Tensor::W1), QB, q->l1_weights);  // both [32][512], row-major
    quantize_into(net.tensor(Tensor::w2), QB, q->out_weights);
    q->out_bias = static_cast<std::int32_t>(quantize_value(net.tensor(Tensor::b2)[0], QA * QB,
                                                           std::numeric_limits<std::int32_t>::min(),
                                                           std::numeric_limits<std::int32_t>::max()));
    return q;
}

std::int32_t max_accumulator(const Network& net, std::span<const Sample> samples) {
    std::int32_t worst = 0;
    std::array<std::int32_t, Hidden> acc{};
    for (const Sample& s : samples) {
        for (const auto* features : {s.stm.data(), s.nstm.data()}) {
            for (int i = 0; i < Hidden; ++i) acc[static_cast<std::size_t>(i)] = net.ft_bias[static_cast<std::size_t>(i)];
            for (int k = 0; k < s.count; ++k) {
                const std::int16_t* row = net.ft_weights.data() + static_cast<std::ptrdiff_t>(features[k]) * Hidden;
                for (int i = 0; i < Hidden; ++i) acc[static_cast<std::size_t>(i)] += row[i];
            }
            for (std::int32_t v : acc) worst = std::max(worst, std::abs(v));
        }
    }
    return worst;
}

}  // namespace chess::nnue::train
