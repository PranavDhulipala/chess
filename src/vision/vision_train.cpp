/**
 * @file vision_train.cpp
 * @brief Trains the screenshot reader's square classifier on synthetic
 *        boards and writes its weights file.
 *
 *   bash scripts/fetch-piece-sets.sh                       (once: lichess's piece sets)
 *   vision_train --out src/vision/chess-squares.cvsn
 *   vision_train --pieces DIR --boards 20000 --epochs 12 --test-sets staunty,tatiana --threads 8 --seed 1
 *
 * Every set in the piece directory plus the app's own glyphs is used for
 * training, except the test sets: their accuracy is printed after each epoch,
 * and at the end over whole screenshots (board finder included). The same
 * seed gives the same file for any thread count.
 */
#include <QGuiApplication>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "nnue/train/adam.hpp"
#include "vision/recognize.hpp"
#include "vision/render.hpp"

namespace {

using namespace chess;
using namespace chess::vision;
using nnue::train::Rng;

constexpr int Batch = 128;
constexpr int Chunks = 16;  // a batch is split the same way whatever the thread count, so results don't depend on it
constexpr float InputScale = 4096;  // inputs are kept as int16 to save memory

struct Options {
    std::filesystem::path pieces = std::filesystem::path(qEnvironmentVariable("HOME").toStdString()) / ".cache/chess-vision/pieces";
    std::filesystem::path out = "chess-squares.cvsn";
    int boards = 20000;
    int epochs = 12;
    int threads = static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
    std::uint64_t seed = 1;
    std::vector<std::string> test_sets{"staunty", "tatiana"};
};

struct Samples {
    std::vector<std::int16_t> inputs;  // Inputs per sample
    std::vector<int> labels;

    void add(const std::array<float, Inputs>& input, int label) {
        for (const float x : input) inputs.push_back(static_cast<std::int16_t>(std::lround(x * InputScale)));
        labels.push_back(label);
    }
    std::array<float, Inputs> input(std::size_t i) const {
        std::array<float, Inputs> out{};
        for (std::size_t k = 0; k < out.size(); ++k) out[k] = inputs[i * Inputs + k] / InputScale;
        return out;
    }
    std::size_t size() const { return labels.size(); }
};

// Mirrored pieces are still the same pieces (knights face either way across sets).
void mirror(std::array<float, Inputs>& input) {
    for (auto row = input.begin(); row != input.end(); row += InputSide) std::reverse(row, row + InputSide);
}

// Renders boards and cuts them into squares. Training squares are cut a
// little off the true grid, as the board finder may be, half of them are
// mirrored, and only about a third of the empty squares (easy and plentiful) are kept.
Samples make_samples(const BoardRenderer& renderer, const std::vector<std::size_t>& sets, int boards, bool training, Rng& rng) {
    Samples out;
    for (int b = 0; b < boards; ++b) {
        const auto pieces = random_position(rng, rng.uniform() < 0.5);
        const bool white_at_bottom = rng.uniform() < 0.5;
        const Picture pic = renderer.render(pieces, white_at_bottom, sets[static_cast<std::size_t>(b) % sets.size()], rng.uniform() < 0.3, rng);
        BoardRect rect = pic.board;
        if (training) {
            const double s = rect.width / 8;
            rect.x += (rng.uniform() - 0.5) * 0.08 * s;
            rect.y += (rng.uniform() - 0.5) * 0.08 * s;
            rect.width *= 1 + (rng.uniform() - 0.5) * 0.03;
            rect.height *= 1 + (rng.uniform() - 0.5) * 0.03;
        }
        for (int row = 0; row < 8; ++row)
            for (int col = 0; col < 8; ++col) {
                const Square sq = white_at_bottom ? make_square(col, 7 - row) : make_square(7 - col, row);
                const int label = piece_class(pieces[static_cast<std::size_t>(sq)]);
                if (label == 0 && training && rng.uniform() > 0.35) continue;
                auto input = square_input(pic.image, rect, col, row);
                if (training && rng.uniform() < 0.5) mirror(input);
                out.add(input, label);
            }
    }
    return out;
}

// Runs work(chunk) for chunk = 0..Chunks-1 on up to `threads` threads.
template <class Work>
void parallel_chunks(int threads, Work work) {
    std::vector<std::jthread> pool;
    for (int t = 0; t < std::min(threads, Chunks); ++t)
        pool.emplace_back([&, t] {
            for (int c = t; c < Chunks; c += threads) work(c);
        });
}

double accuracy(const SquareNet& net, const Samples& samples, int threads) {
    std::array<std::size_t, Chunks> right{};
    parallel_chunks(threads, [&](int c) {
        for (std::size_t i = static_cast<std::size_t>(c); i < samples.size(); i += Chunks)
            if (net.classify(samples.input(i)) == samples.labels[i]) ++right[static_cast<std::size_t>(c)];
    });
    std::size_t total = 0;
    for (const std::size_t r : right) total += r;
    return 100.0 * static_cast<double>(total) / static_cast<double>(samples.size());
}

void train(SquareNet& net, const Samples& data, const Samples& test, const Options& o, Rng& rng) {
    nnue::train::Adam adam(net.params().size(), {.lr = 1e-3f});
    std::vector<std::uint32_t> order(data.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = static_cast<std::uint32_t>(i);
    const std::size_t count = net.params().size(), slice = (count + Chunks - 1) / Chunks;
    std::vector<std::vector<float>> grads(Chunks, std::vector<float>(count));
    std::vector<float> total(count);
    for (int epoch = 1; epoch <= o.epochs; ++epoch) {
        const auto start = std::chrono::steady_clock::now();
        // Cosine decay from lr to lr / 20 over the run.
        const double progress = static_cast<double>(epoch - 1) / std::max(1, o.epochs - 1);
        adam.set_lr(static_cast<float>(1e-3 * (0.05 + 0.95 * 0.5 * (1 + std::cos(3.14159265 * progress)))));
        rng.shuffle(std::span<std::uint32_t>(order));
        double loss = 0;
        for (std::size_t first = 0; first + Batch <= order.size(); first += Batch) {
            std::array<double, Chunks> chunk_loss{};
            parallel_chunks(o.threads, [&](int c) {
                auto& g = grads[static_cast<std::size_t>(c)];
                std::ranges::fill(g, 0.0f);
                for (std::size_t i = first + static_cast<std::size_t>(c); i < first + Batch; i += Chunks)
                    chunk_loss[static_cast<std::size_t>(c)] += net.backward(data.input(order[i]), data.labels[order[i]], g);
            });
            for (const double l : chunk_loss) loss += l;
            // Sum the chunks' gradients in chunk order and step, one slice of the parameters per task.
            adam.begin_step();
            parallel_chunks(o.threads, [&](int c) {
                const std::size_t from = static_cast<std::size_t>(c) * slice, to = std::min(count, from + slice);
                for (std::size_t k = from; k < to; ++k) {
                    float sum = 0;
                    for (const auto& g : grads) sum += g[k];
                    total[k] = sum / Batch;
                }
                adam.update(net.params().subspan(from, to - from), std::span<const float>(total).subspan(from, to - from), from);
            });
        }
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        std::printf("epoch %2d  loss %.4f  held-out squares %.2f%%  (%.0f s)\n", epoch, loss / static_cast<double>(order.size()),
                    accuracy(net, test, o.threads), seconds);
        std::fflush(stdout);
    }
}

// The whole pipeline (board finder, classifier, orientation) on screenshots drawn with the test sets.
void check_screenshots(const SquareNet& net, const BoardRenderer& renderer, const std::vector<std::size_t>& sets, Rng& rng) {
    constexpr int Shots = 200;
    int found = 0, exact = 0, oriented = 0, squares_right = 0;
    for (int i = 0; i < Shots; ++i) {
        const auto pieces = random_position(rng, false);
        const bool white_at_bottom = rng.uniform() < 0.5;
        const Picture pic = renderer.render(pieces, white_at_bottom, sets[static_cast<std::size_t>(i) % sets.size()], true, rng);
        const auto seen = recognize(pic.image, net);
        if (!seen) continue;
        ++found;
        oriented += seen->white_at_bottom == white_at_bottom;
        // Squares are compared in picture order, so a wrong orientation guess doesn't count twice.
        int right = 0;
        for (Square sq = 0; sq < 64; ++sq) {
            const Square shown = seen->white_at_bottom == white_at_bottom ? sq : 63 - sq;
            right += seen->pieces[static_cast<std::size_t>(shown)] == pieces[static_cast<std::size_t>(sq)];
        }
        squares_right += right;
        exact += right == 64;
    }
    std::printf("screenshots: board found %d/%d, squares right %.2f%%, every square right %d/%d, orientation right %d/%d\n", found, Shots,
                found ? 100.0 * squares_right / (64.0 * found) : 0.0, exact, found, oriented, found);
}

}  // namespace

int main(int argc, char* argv[]) {
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    Options o;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string flag = argv[i], value = argv[i + 1];
        if (flag == "--pieces") o.pieces = value;
        else if (flag == "--out") o.out = value;
        else if (flag == "--boards") o.boards = std::stoi(value);
        else if (flag == "--epochs") o.epochs = std::stoi(value);
        else if (flag == "--threads") o.threads = std::max(1, std::stoi(value));
        else if (flag == "--seed") o.seed = std::stoull(value);
        else if (flag == "--test-sets") {
            o.test_sets.clear();
            for (std::size_t from = 0; from <= value.size();) {
                const std::size_t comma = std::min(value.find(',', from), value.size());
                o.test_sets.push_back(value.substr(from, comma - from));
                from = comma + 1;
            }
        } else {
            std::fprintf(stderr, "unknown option %s (see the comment at the top of vision_train.cpp)\n", flag.c_str());
            return 2;
        }
    }

    std::vector<std::string> names{std::string(FontSet)};
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(o.pieces, ec))
        if (entry.is_directory()) names.push_back(entry.path().filename().string());
    std::sort(names.begin() + 1, names.end());
    const BoardRenderer renderer(o.pieces, names);
    std::vector<std::size_t> train_sets, test_sets;
    for (std::size_t i = 0; i < renderer.sets().size(); ++i)
        (std::ranges::count(o.test_sets, renderer.sets()[i]) ? test_sets : train_sets).push_back(i);
    if (test_sets.empty() || train_sets.size() < 2) {
        std::fprintf(stderr, "need piece sets in %s (bash scripts/fetch-piece-sets.sh), including the test sets\n", o.pieces.string().c_str());
        return 1;
    }
    std::printf("%zu training sets, %zu test sets\n", train_sets.size(), test_sets.size());
    // The app's own pieces (set 0) matter most: draw them four times as often as any other set.
    if (train_sets.front() == 0) train_sets.insert(train_sets.end(), 3, 0);

    Rng rng(o.seed);
    const Samples data = make_samples(renderer, train_sets, o.boards, true, rng);
    const Samples test = make_samples(renderer, test_sets, std::max(50, o.boards / 20), false, rng);
    std::printf("%zu training squares, %zu held-out squares\n", data.size(), test.size());

    SquareNet net;
    net.randomize(o.seed);
    train(net, data, test, o, rng);
    net.quantize();
    std::printf("quantised: held-out squares %.2f%%\n", accuracy(net, test, o.threads));
    check_screenshots(net, renderer, test_sets, rng);

    const auto bytes = net.save();
    std::ofstream file(o.out, std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!file) {
        std::fprintf(stderr, "cannot write %s\n", o.out.string().c_str());
        return 1;
    }
    std::printf("wrote %s (%zu bytes)\n", o.out.string().c_str(), bytes.size());
    return 0;
}
