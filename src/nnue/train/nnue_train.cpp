/**
 * @file nnue_train.cpp
 * @brief nnue_train: generates labelled positions, trains the NNUE network
 *        and writes the .nnue file the engine loads.
 *
 *   nnue_train --out my.nnue                                 the default recipe, on the GPU if there is one
 *   nnue_train --out my.nnue --positions 1000000 --epochs 20
 *   nnue_train --out my.nnue --device cpu --threads 8         the CPU trainer
 *   nnue_train --write-data train.cctd --positions 1000000   generate + label only
 *   nnue_train --data train.cctd --out my.nnue               train on a data file
 *
 * Pipeline: random games (seeded) -> material + piece-square labels ->
 * float training (Adam, sigmoid-scaled MSE) -> quantize -> the weights file
 * -> load it back and check it with every evaluator backend.
 *
 * Training runs on the GPU (CUDA) when the program was built with a CUDA
 * compiler and a device is visible; otherwise on the CPU. Both are
 * deterministic: the same seed gives the same file (on the CPU for any
 * thread count; on the GPU unless --gpu-reduction atomic).
 */

#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <format>
#include <memory>
#include <print>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "nnue/evaluator.hpp"
#include "nnue/network.hpp"
#include "nnue/train/backprop.hpp"
#include "nnue/train/data_file.hpp"
#include "nnue/train/labels.hpp"
#include "nnue/train/positions.hpp"
#include "nnue/train/quantize.hpp"
#include "nnue/train/trainer.hpp"

#if defined(CHESS_HAS_CUDA_TRAINER)
#include "nnue/train/gpu_trainer.hpp"
#endif

namespace {

using namespace chess;
using namespace chess::nnue::train;

constexpr std::string_view Usage =
    "usage: nnue_train [--out FILE.nnue] [--data FILE.cctd | --positions N] [--write-data FILE.cctd]\n"
    "                  [--epochs N] [--batch N] [--lr X] [--seed N]\n"
    "                  [--device auto|cuda|cpu] [--threads N] [--gpu-reduction ordered|atomic]\n"
    "  --out         where to write the trained network\n"
    "  --positions   random-game positions to generate and label (default 30000)\n"
    "  --data        train on a .cctd file instead of generating positions\n"
    "  --write-data  write the generated, labelled positions to a .cctd file\n"
    "  --device      auto (default): the GPU if built with CUDA and one is visible, else the CPU\n"
    "  --threads     CPU trainer threads (default: all cores)\n"
    "  --gpu-reduction  ordered (default, same bytes every run) or atomic (atomicAdd, not reproducible)\n"
    "  --epochs 12  --batch 256  --lr 0.002  --seed 1\n";

template <class T>
bool parse_number(std::string_view text, T& out) {
    const char* first = std::to_address(text.begin());
    const char* end = std::to_address(text.end());
    const auto [ptr, ec] = std::from_chars(first, end, out);
    return ec == std::errc{} && ptr == end;
}

struct Args {
    std::string out, data, write_data;
    std::size_t positions = 30000;
    TrainOptions train;
    float lr = 2e-3f;
    int threads = static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
    std::string device = "auto";
    bool gpu_atomic = false;
};

bool parse_args(int argc, char** argv, Args& a) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view flag = argv[i];
        if (i + 1 >= argc) return false;
        const std::string_view value = argv[++i];
        bool ok = true;
        if (flag == "--out") a.out = value;
        else if (flag == "--data") a.data = value;
        else if (flag == "--write-data") a.write_data = value;
        else if (flag == "--positions") ok = parse_number(value, a.positions) && a.positions > 0;
        else if (flag == "--epochs") ok = parse_number(value, a.train.epochs) && a.train.epochs >= 0;
        else if (flag == "--batch") ok = parse_number(value, a.train.batch) && a.train.batch > 0;
        else if (flag == "--lr") ok = parse_number(value, a.lr) && a.lr > 0;
        else if (flag == "--seed") ok = parse_number(value, a.train.seed);
        else if (flag == "--threads") ok = parse_number(value, a.threads) && a.threads > 0;
        else if (flag == "--device") {
            a.device = value;
            ok = a.device == "auto" || a.device == "cuda" || a.device == "cpu";
        } else if (flag == "--gpu-reduction") {
            a.gpu_atomic = value == "atomic";
            ok = value == "atomic" || value == "ordered";
        }
        else return false;
        if (!ok) return false;
    }
    return !a.out.empty() || !a.write_data.empty();
}

std::vector<Record> generate(std::size_t count, std::uint64_t seed) {
    Rng rng(seed);
    std::vector<Record> records;
    records.reserve(count);
    for (const Position& pos : random_positions(count, rng)) records.push_back(make_record(pos, material_pst_eval(pos)));
    return records;
}

// Loads the written file back and checks it the way the engine will use it.
int check_export(const std::string& path, const FloatNetwork<float>& net, std::span<const Record> data) {
    auto loaded = nnue::load_network(path);
    if (!loaded) {
        std::print("error: cannot load {} back: {}\n", path, nnue::to_string(loaded.error()));
        return 1;
    }
    const std::size_t n = std::min<std::size_t>(500, data.size());
    std::vector<nnue::Evaluator> evaluators;
    for (nnue::Backend b : nnue::available_backends()) evaluators.emplace_back(*loaded, b);
    double label_error = 0, quant_error = 0;
    std::vector<Sample> samples;
    for (std::size_t i = 0; i < n; ++i) {
        const auto pos = record_position(data[i]);
        if (!pos) continue;
        const std::int32_t raw = evaluators.front().evaluate_raw(*pos);
        for (const auto& e : evaluators)
            if (e.evaluate_raw(*pos) != raw) {
                std::print("error: backend {} disagrees with {}\n", nnue::to_string(e.backend()),
                                  nnue::to_string(evaluators.front().backend()));
                return 1;
            }
        const int cpp = nnue::to_centipawns(raw);
        const Sample s = record_sample(data[i]);
        samples.push_back(s);
        label_error += std::abs(static_cast<double>(data[i].score) - cpp);
        quant_error += std::abs(static_cast<double>(forward(net, s)) * nnue::OutputScale - cpp);
    }
    std::print("checked on {} positions with {} backend(s): mean |label - engine| = {:.1f} cp, "
                      "mean |float - quantized| = {:.1f} cp\n",
                      samples.size(), evaluators.size(), label_error / static_cast<double>(samples.size()),
                      quant_error / static_cast<double>(samples.size()));
    const std::int32_t acc = max_accumulator(**loaded, samples);
    if (acc > 32767)
        std::print("warning: an accumulator reaches {} and would wrap in int16: the network is unusable\n", acc);
    return 0;
}

int run(int argc, char** argv) {
    Args args;
    if (!parse_args(argc, argv, args)) {
        std::print(stderr, "{}", Usage);
        return 2;
    }

    const auto t0 = std::chrono::steady_clock::now();
    auto seconds_since = [](auto start) {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    };
    std::vector<Record> data;
    if (!args.data.empty()) {
        auto read = read_data(args.data);
        if (!read) {
            std::print("error: {}: {}\n", args.data, to_string(read.error()));
            return 1;
        }
        data = std::move(*read);
        std::print("{} positions from {}\n", data.size(), args.data);
    } else {
        data = generate(args.positions, args.train.seed);
        std::print("{} positions from random games, labels by material+PST ({:.1f}s)\n", data.size(),
                          seconds_since(t0));
    }
    if (!args.write_data.empty()) {
        if (!write_data(data, args.write_data)) {
            std::print("error: cannot write {}\n", args.write_data);
            return 1;
        }
        std::print("wrote {}\n", args.write_data);
    }
    if (args.out.empty()) return 0;

    // Different streams for the data and the weights: same seed, independent draws.
    const FloatNetwork<float> initial = initial_network<float>(args.train.seed ^ 0x1D1D'1D1D'1D1D'1D1DULL);
    const AdamOptions adam{.lr = args.lr};
    std::unique_ptr<TrainerBackend> backend;
#if defined(CHESS_HAS_CUDA_TRAINER)
    if (args.device == "cuda" || (args.device == "auto" && cuda::device_available())) {
        try {
            backend = std::make_unique<GpuTrainer>(initial, adam, args.train.batch,
                                                   args.gpu_atomic ? cuda::Reduction::Atomic : cuda::Reduction::Ordered);
            std::print("training on the GPU: {}\n", cuda::device_description());
        } catch (const std::exception& e) {
            std::print("error: {}\n", e.what());
            if (args.device == "cuda") return 1;
            std::print("falling back to the CPU\n");
        }
    }
#else
    if (args.device == "cuda") {
        std::print("error: this nnue_train was built without CUDA (configure with a CUDA compiler)\n");
        return 1;
    }
#endif
    if (!backend) {
        backend = std::make_unique<CpuTrainer>(initial, adam, args.threads);
        std::print("training on the CPU, {} thread(s)\n", args.threads);
    }
    const auto t1 = std::chrono::steady_clock::now();
    train_epochs(*backend, data, args.train, [](const EpochReport& r) {
        std::print("epoch {:2}  loss {:.6f}  {:.2f}s  {:.0f} positions/s\n", r.epoch, r.loss, r.seconds,
                          static_cast<double>(r.samples) / r.seconds);
    });
    std::print("trained in {:.1f}s\n", seconds_since(t1));

    const FloatNetwork<float> net = backend->network();
    if (!nnue::save_network(*quantize(net), args.out)) {
        std::print("error: cannot write {}\n", args.out);
        return 1;
    }
    std::print("wrote {}\n", args.out);
    return check_export(args.out, net, data);
}

}  // namespace

int main(int argc, char** argv) {
    // Out of memory or a CUDA failure throws: report it instead of aborting.
    try {
        return run(argc, argv);
    } catch (const std::exception& e) {
        std::fputs("error: ", stderr);
        std::fputs(e.what(), stderr);
        std::fputs("\n", stderr);
    } catch (...) {
        std::fputs("error: unknown exception\n", stderr);
    }
    return 1;
}
