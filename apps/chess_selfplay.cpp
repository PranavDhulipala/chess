// chess_selfplay: self-play training data for the NNUE (track 10D).
//
//   chess_selfplay --games 2000 --nodes 5000 --threads 8 --out data/selfplay/gen1.bin [--nnue <file>] [--seed 1]
//
// Appends 36-byte records (src/selfplay/selfplay.hpp) to --out and prints
// positions per second. Without --nnue our engine plays with PeSTO.

#include <charconv>
#include <cstdio>
#include <format>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>

#include "search/nnue_evaluator.hpp"
#include "selfplay/selfplay.hpp"

namespace {

template <class T>
bool parse(std::string_view s, T& out) {
    const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
    return ec == std::errc{} && p == s.data() + s.size();
}

int usage() {
    std::cerr << "usage: chess_selfplay --out FILE [--games N] [--nodes N] [--threads N] [--seed N]\n"
                 "                      [--random-plies N] [--nnue FILE]\n";
    return 2;
}

}  // namespace

int main(int argc, char** argv) {
    using namespace chess;
    selfplay::Settings settings;
    int games = 100, threads = 1;
    std::uint64_t seed = 1;
    std::string out, nnue;
    for (int i = 1; i < argc; ++i) {
        const std::string_view a = argv[i];
        if (i + 1 >= argc) return usage();
        const std::string_view v = argv[++i];
        bool ok = true;
        if (a == "--out") out = v;
        else if (a == "--nnue") nnue = v;
        else if (a == "--games") ok = parse(v, games);
        else if (a == "--nodes") ok = parse(v, settings.nodes);
        else if (a == "--threads") ok = parse(v, threads);
        else if (a == "--seed") ok = parse(v, seed);
        else if (a == "--random-plies") ok = parse(v, settings.random_plies);
        else return usage();
        if (!ok) return usage();
    }
    if (out.empty()) return usage();

    const auto setup = search::make_evaluator({.use_nnue = !nnue.empty(), .eval_file = nnue});
    if (!nnue.empty() && !setup.nnue) {
        std::cerr << "chess_selfplay: " << setup.description << '\n';
        return 1;
    }
    std::ofstream file(out, std::ios::binary | std::ios::app);
    if (!file) {
        std::cerr << "chess_selfplay: can't open " << out << '\n';
        return 1;
    }
    std::cerr << std::format("{} games, {} nodes/move, {} threads, eval {}\n", games, settings.nodes, threads,
                             setup.description);

    const auto stats = selfplay::run(
        *setup.evaluator, settings, games, threads, seed,
        [&](const std::vector<selfplay::Record>& records) {
            file.write(reinterpret_cast<const char*>(records.data()),
                       static_cast<std::streamsize>(records.size() * sizeof(selfplay::Record)));
        },
        [&](const selfplay::RunStats& s) {
            if (s.games % 50 == 0)
                std::cerr << std::format("\r{} games  {} positions  {:.0f} pos/s ", s.games, s.positions,
                                         s.positions / s.seconds);
        });
    std::cerr << '\n';
    std::cout << std::format("games {}  positions {}  duplicates {}  {:.1f} s  {:.0f} positions/s ({:.0f} per thread)\n",
                             stats.games, stats.positions, stats.duplicates, stats.seconds,
                             stats.positions / stats.seconds, stats.positions / stats.seconds / threads);
    return file ? 0 : 1;
}
