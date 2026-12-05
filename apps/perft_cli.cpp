// chess_perft [depth] [fen]
// Counts positions reachable in `depth` moves, listed per first move, and
// reports speed. Compare with Stockfish: "position fen <fen>" then "go perft <depth>".

#include <charconv>
#include <chrono>
#include <cstdint>
#include <format>
#include <iostream>
#include <string>
#include <string_view>

#include "core/notation.hpp"
#include "core/perft.hpp"

namespace {

constexpr int MaxDepth = 10;  // depth 10 from the start position is ~70 trillion nodes: enough

}  // namespace

int main(int argc, char** argv) {
    // Validate the command line instead of trusting it (atoi("abc") is 0, atoi("1e9") is 1).
    int depth = 5;
    if (argc > 1) {
        const std::string_view arg = argv[1];
        const auto [end, ec] = std::from_chars(arg.data(), arg.data() + arg.size(), depth);
        if (ec != std::errc{} || end != arg.data() + arg.size() || depth < 1 || depth > MaxDepth) {
            std::cerr << std::format("usage: chess_perft [depth 1..{}] [fen]\n", MaxDepth);
            return 2;
        }
    }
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
