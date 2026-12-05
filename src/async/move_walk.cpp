#include "async/move_walk.hpp"

namespace chess::async {

Generator<Move> legal_moves(Position pos) {
    for (const Move& m : pos.legal_moves()) co_yield m;
}

Generator<std::vector<Move>> move_sequences(Position pos, int depth) {
    // BEGIN SOLUTION(track5): Depth-first walk with nested generators: yield each move sequence of length `depth`, lazily.
    if (depth <= 0) {
        co_yield std::vector<Move>{};
        co_return;
    }
    for (const Move& m : legal_moves(pos)) {
        for (const auto& rest : move_sequences(pos.after(m), depth - 1)) {
            std::vector<Move> line;
            line.reserve(rest.size() + 1);
            line.push_back(m);
            line.insert(line.end(), rest.begin(), rest.end());
            co_yield line;
        }
    }
    // STUB (void)pos; (void)depth;
    // STUB co_return;
    // END SOLUTION
}

}  // namespace chess::async
