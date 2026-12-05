#include "core/perft.hpp"

#include "core/check.hpp"

namespace chess {

std::uint64_t perft(const Position& pos, int depth) {
    if (depth <= 0) return 1;
    const auto moves = pos.legal_moves();
    if (depth == 1) return moves.size();  // "bulk counting": no need to play the last move
    std::uint64_t nodes = 0;
    for (const Move& m : moves) nodes += perft(pos.after(m), depth - 1);
    return nodes;
}

std::vector<std::pair<Move, std::uint64_t>> perft_divide(const Position& pos, int depth) {
    CHESS_CHECK(depth >= 1, "perft_divide needs depth >= 1");  // track 3: a precondition that stays on
    std::vector<std::pair<Move, std::uint64_t>> result;
    for (const Move& m : pos.legal_moves()) result.emplace_back(m, perft(pos.after(m), depth - 1));
    return result;
}

}  // namespace chess
