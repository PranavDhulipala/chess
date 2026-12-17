/**
 * @file square_net.cpp
 * @brief The square input, the network's passes and its weights file.
 */
#include "vision/square_net.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <iterator>

#include "nnue/little_endian.hpp"
#include "nnue/train/dense.hpp"
#include "nnue/train/random.hpp"

namespace chess::vision {

namespace {

namespace train = nnue::train;

constexpr std::uint32_t Magic = 0x4E535643;  // "CVSN"
constexpr std::uint32_t Version = 1;

constexpr int Places = (InputSide - SquareNet::Patch) / SquareNet::Stride + 1;  // per axis
constexpr int PatchInputs = 2 * SquareNet::Patch * SquareNet::Patch;
constexpr int Features = Places * Places * SquareNet::Filters;

struct Layer {
    int in, out;
    std::size_t weights;  // offset of W[out][in] in the parameters; the biases follow
};
constexpr std::array<Layer, 3> Layers = {{
    {PatchInputs, SquareNet::Filters, 0},
    {Features, SquareNet::Hidden, std::size_t{PatchInputs} * SquareNet::Filters + SquareNet::Filters},
    {SquareNet::Hidden, Classes,
     std::size_t{PatchInputs} * SquareNet::Filters + SquareNet::Filters + std::size_t{Features} * SquareNet::Hidden + SquareNet::Hidden},
}};
constexpr std::size_t ParamCount = Layers[2].weights + std::size_t{SquareNet::Hidden} * Classes + Classes;

std::size_t biases(const Layer& l) { return l.weights + static_cast<std::size_t>(l.in) * l.out; }

// The smallest power of two e such that every |w| in the row is <= 127 * 2^e.
int row_exponent(std::span<const float> row) {
    float largest = 0;
    for (const float w : row) largest = std::max(largest, std::abs(w));
    if (largest == 0) return 0;
    int e = 0;
    const double f = std::frexp(static_cast<double>(largest) / 127.0, &e);  // largest / 127 = f * 2^e, f in [0.5, 1)
    return f == 0.5 ? e - 1 : e;
}

std::int8_t quantized(float w, int e) { return static_cast<std::int8_t>(std::clamp(std::lround(std::ldexp(w, -e)), -127L, 127L)); }

// The pixel range [first, last) whose centres fall in [from, from + length); at least one pixel.
std::pair<int, int> pixels(double from, double length, int size) {
    int first = static_cast<int>(std::ceil(from - 0.5)), last = static_cast<int>(std::ceil(from + length - 0.5));
    if (last <= first) first = static_cast<int>(std::floor(from + length / 2)), last = first + 1;
    return {std::clamp(first, 0, size - 1), std::clamp(last, 1, size)};
}

constexpr int Pixels = InputSide * InputSide;

// The mean brightness of a window of the picture, as Pixels cells.
std::array<float, Pixels> sample(const Image& image, double x0, double y0, double width, double height) {
    const double w = width / InputSide, h = height / InputSide;
    std::array<float, Pixels> grey{};
    for (int v = 0; v < InputSide; ++v) {
        const auto [ya, yb] = pixels(y0 + v * h, h, image.height);
        for (int u = 0; u < InputSide; ++u) {
            const auto [xa, xb] = pixels(x0 + u * w, w, image.width);
            float sum = 0;
            for (int y = ya; y < yb; ++y)
                for (int x = xa; x < xb; ++x) sum += image.grey(x, y);
            grey[static_cast<std::size_t>(v) * InputSide + static_cast<std::size_t>(u)] = sum / static_cast<float>((yb - ya) * (xb - xa));
        }
    }
    return grey;
}

}  // namespace

std::array<float, Inputs> square_input(const Image& image, const BoardRect& board, int col, int row) {
    const double sw = board.width / 8, sh = board.height / 8, x0 = board.x + col * sw, y0 = board.y + row * sh;
    const std::array<float, Pixels> grey = sample(image, x0, y0, sw, sh);
    // The square's own colour: the median of its outermost ring, which pieces seldom reach.
    std::vector<float> ring;
    for (int i = 0; i < InputSide; ++i)
        for (const int k : {i, (InputSide - 1) * InputSide + i, i * InputSide, i * InputSide + InputSide - 1})
            ring.push_back(grey[static_cast<std::size_t>(k)]);
    std::ranges::nth_element(ring, ring.begin() + static_cast<std::ptrdiff_t>(ring.size() / 2));
    const float level = ring[ring.size() / 2];

    // Relative brightness finds the piece on any square; absolute brightness tells its colour.
    std::array<float, Inputs> out{};
    for (std::size_t i = 0; i < grey.size(); ++i) {
        out[i] = (grey[i] - level) / 100.0f;
        out[Pixels + i] = (grey[i] - 128.0f) / 128.0f;
    }
    return out;
}

int piece_class(Piece piece) {
    if (piece.empty()) return 0;
    return static_cast<int>(piece.type) + (piece.color == Color::Black ? 6 : 0);
}

Piece class_piece(int cls) {
    if (cls <= 0) return NoPiece;
    return {static_cast<PieceType>((cls - 1) % 6 + 1), cls > 6 ? Color::Black : Color::White};
}

// The activations of one forward pass, kept for the backward pass.
struct SquareNet::Pass {
    std::array<std::array<float, PatchInputs>, std::size_t{Places} * Places> patches;
    std::array<float, Features> z0, a0;
    std::array<float, Hidden> z1, a1;
    std::array<float, Classes> logits;
};

SquareNet::SquareNet() : params_(ParamCount, 0.0f) {}

void SquareNet::randomize(std::uint64_t seed) {
    train::Rng rng(seed);
    std::ranges::fill(params_, 0.0f);
    for (const Layer& l : Layers)
        for (std::size_t i = l.weights; i < biases(l); ++i)
            params_[i] = static_cast<float>(rng.normal(0.0, 1.0 / std::sqrt(static_cast<double>(l.in))));
}

void SquareNet::forward(std::span<const float, Inputs> input, Pass& p) const {
    const float* w = params_.data();
    // The first layer is one small dense layer applied to every patch.
    for (int place = 0; place < Places * Places; ++place) {
        float* patch = p.patches[static_cast<std::size_t>(place)].data();
        const int left = place % Places * Stride, top = place / Places * Stride;
        for (int channel = 0; channel < 2; ++channel)
            for (int y = 0; y < Patch; ++y)
                for (int x = 0; x < Patch; ++x) {
                    const int at = channel * Pixels + (top + y) * InputSide + left + x;
                    *patch++ = input[static_cast<std::size_t>(at)];
                }
        train::dense_forward(w + Layers[0].weights, w + biases(Layers[0]), p.patches[static_cast<std::size_t>(place)].data(),
                             p.z0.data() + static_cast<std::ptrdiff_t>(place) * Filters, Filters, PatchInputs);
    }
    train::clipped_relu_forward(p.z0.data(), p.a0.data(), Features);
    train::dense_forward(w + Layers[1].weights, w + biases(Layers[1]), p.a0.data(), p.z1.data(), Hidden, Features);
    train::clipped_relu_forward(p.z1.data(), p.a1.data(), Hidden);
    train::dense_forward(w + Layers[2].weights, w + biases(Layers[2]), p.a1.data(), p.logits.data(), Classes, Hidden);
}

int SquareNet::classify(std::span<const float, Inputs> input) const {
    // The square and its mirror image (pieces face either way across sets) vote together.
    std::array<float, Inputs> mirrored{};
    std::ranges::copy(input, mirrored.begin());
    for (auto row = mirrored.begin(); row != mirrored.end(); row += InputSide) std::reverse(row, row + InputSide);
    Pass p{}, q{};
    forward(input, p);
    forward(mirrored, q);
    for (std::size_t k = 0; k < p.logits.size(); ++k) p.logits[k] += q.logits[k];
    return static_cast<int>(std::ranges::max_element(p.logits) - p.logits.begin());
}

float SquareNet::backward(std::span<const float, Inputs> input, int label, std::span<float> grads) const {
    Pass p{};
    forward(input, p);
    // Softmax cross-entropy: dL/dlogit = softmax - one_hot(label).
    const float top = std::ranges::max(p.logits);
    std::array<float, Classes> d{};
    float total = 0;
    for (int k = 0; k < Classes; ++k) total += d[static_cast<std::size_t>(k)] = std::exp(p.logits[static_cast<std::size_t>(k)] - top);
    for (float& x : d) x /= total;
    const float loss = -std::log(std::max(d[static_cast<std::size_t>(label)], 1e-12f));
    d[static_cast<std::size_t>(label)] -= 1.0f;

    const float* w = params_.data();
    float* g = grads.data();
    std::array<float, Hidden> d1{};
    std::array<float, Features> d0{};
    train::dense_backward(w + Layers[2].weights, p.a1.data(), d.data(), g + Layers[2].weights, g + biases(Layers[2]), d1.data(), Classes, Hidden);
    train::clipped_relu_backward(p.z1.data(), d1.data(), d1.data(), Hidden);
    train::dense_backward(w + Layers[1].weights, p.a0.data(), d1.data(), g + Layers[1].weights, g + biases(Layers[1]), d0.data(), Hidden, Features);
    train::clipped_relu_backward(p.z0.data(), d0.data(), d0.data(), Features);
    for (int place = 0; place < Places * Places; ++place)
        train::dense_backward(w + Layers[0].weights, p.patches[static_cast<std::size_t>(place)].data(), d0.data() + static_cast<std::ptrdiff_t>(place) * Filters,
                              g + Layers[0].weights, g + biases(Layers[0]), static_cast<float*>(nullptr), Filters, PatchInputs);
    return loss;
}

void SquareNet::quantize() {
    for (const Layer& l : Layers)
        for (int j = 0; j < l.out; ++j) {
            const std::span<float> row(params_.data() + l.weights + static_cast<std::size_t>(j) * l.in, static_cast<std::size_t>(l.in));
            const int e = row_exponent(row);
            for (float& w : row) w = static_cast<float>(std::ldexp(static_cast<double>(quantized(w, e)), e));
        }
}

std::vector<std::byte> SquareNet::save() const {
    nnue::LittleEndianWriter out;
    for (const std::uint32_t v : {Magic, Version, std::uint32_t{InputSide}, std::uint32_t{Patch}, std::uint32_t{Filters}, std::uint32_t{Hidden}, std::uint32_t{Classes}})
        out.write(v);
    for (const Layer& l : Layers) {
        for (int j = 0; j < l.out; ++j) {
            const std::span<const float> row(params_.data() + l.weights + static_cast<std::size_t>(j) * l.in, static_cast<std::size_t>(l.in));
            const int e = row_exponent(row);
            out.write(static_cast<std::int8_t>(e));
            for (const float w : row) out.write(quantized(w, e));
        }
        for (int j = 0; j < l.out; ++j) out.write(std::bit_cast<std::uint32_t>(params_[biases(l) + static_cast<std::size_t>(j)]));
    }
    return std::move(out.bytes());
}

std::expected<SquareNet, std::string> SquareNet::load(std::span<const std::byte> bytes) {
    std::size_t expected = std::size_t{7} * 4;
    for (const Layer& l : Layers) expected += static_cast<std::size_t>(l.out) * (1 + l.in + 4);
    if (bytes.size() < 8) return std::unexpected("not a square classifier weights file (too short)");
    nnue::LittleEndianReader in(bytes);
    if (in.read<std::uint32_t>() != Magic) return std::unexpected("not a square classifier weights file");
    if (in.read<std::uint32_t>() != Version) return std::unexpected("a square classifier weights file of another version");
    if (bytes.size() != expected) return std::unexpected("the weights file has the wrong size");
    for (const std::uint32_t size : {std::uint32_t{InputSide}, std::uint32_t{Patch}, std::uint32_t{Filters}, std::uint32_t{Hidden}, std::uint32_t{Classes}})
        if (in.read<std::uint32_t>() != size) return std::unexpected("the weights file is for a network of another shape");
    SquareNet net;
    for (const Layer& l : Layers) {
        for (int j = 0; j < l.out; ++j) {
            // A signed 8-bit exponent; clang-tidy sees only signed char.
            const int e = in.read<std::int8_t>();  // NOLINT(bugprone-signed-char-misuse)
            float* row = net.params_.data() + l.weights + static_cast<std::size_t>(j) * l.in;
            for (int i = 0; i < l.in; ++i) row[i] = static_cast<float>(std::ldexp(static_cast<double>(in.read<std::int8_t>()), e));
        }
        for (int j = 0; j < l.out; ++j) net.params_[biases(l) + static_cast<std::size_t>(j)] = std::bit_cast<float>(in.read<std::uint32_t>());
    }
    return net;
}

std::expected<SquareNet, std::string> SquareNet::load_file(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return std::unexpected("cannot open " + path.string());
    std::vector<char> chars((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const auto* first = reinterpret_cast<const std::byte*>(chars.data());
    return load(std::span<const std::byte>(first, chars.size())).transform_error([&](std::string why) {
        return path.string() + ": " + why;
    });
}

}  // namespace chess::vision
