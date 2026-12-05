// chess_perft [depth] [fen]
// Counts positions reachable in `depth` moves, listed per first move, and
// reports speed. Compare with Stockfish: "position fen <fen>" then "go perft <depth>".

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <iostream>
#include <string>

#include "core/notation.hpp"
#include "core/perft.hpp"

int main(int argc, char** argv) {
    const int depth = argc > 1 ? std::atoi(argv[1]) : 5;
    std::string fen(chess::StartFen);
    if (argc > 2) {
        fen.clear();
        for (int i = 2; i < argc; ++i) fen += std::string(i > 2 ? " " : "") + argv[i];  // FEN may arrive split
    }

    const auto pos = chess::Position::from_fen(fen);
    if (!pos) {
        std::cerr << "Invalid FEN: " << pos.error() << '\n';
        return 1;
    }
    std::cout << chess::ascii_board(*pos) << '\n';

    const auto t0 = std::chrono::steady_clock::now();
    std::uint64_t total = 0;
    for (const auto& [move, nodes] : chess::perft_divide(*pos, depth)) {
        std::cout << std::format("{}: {}\n", chess::to_uci(move), nodes);
        total += nodes;
    }
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::cout << std::format("\nNodes searched: {}\nTime: {:.2f} s ({:.1f} M nodes/s)\n", total, secs,
                             secs > 0 ? total / secs / 1e6 : 0.0);
}
