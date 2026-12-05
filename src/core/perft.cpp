#include "core/perft.hpp"

#include "core/check.hpp"
#include "core/movelist.hpp"

namespace chess {

namespace {

// One Position is updated in place (make/unmake) all the way down; moves live
// in a MoveList on the stack. So perft allocates nothing per node.
std::uint64_t perft_in_place(Position& pos, int depth) {
    // BEGIN SOLUTION(track2): Allocation-free perft: MoveList + do_move/undo_move, bulk-count at depth 1.
    MoveList moves;
    pos.generate(moves);
    if (depth == 1) return moves.size();  // "bulk counting": no need to play the last move
    std::uint64_t nodes = 0;
    for (const Move& m : moves) {
        const UndoInfo undo = pos.do_move(m);
        nodes += perft_in_place(pos, depth - 1);
        pos.undo_move(m, undo);
    }
    return nodes;
    // STUB std::uint64_t nodes = 0;
    // STUB for (const Move& m : pos.legal_moves()) nodes += depth == 1 ? 1 : perft(pos.after(m), depth - 1);
    // STUB return nodes;
    // END SOLUTION
}

}  // namespace

std::uint64_t perft(const Position& pos, int depth) {
    if (depth <= 0) return 1;
    Position scratch = pos;
    return perft_in_place(scratch, depth);
}

std::vector<std::pair<Move, std::uint64_t>> perft_divide(const Position& pos, int depth) {
    CHESS_CHECK(depth >= 1, "perft_divide needs depth >= 1");  // track 3: a precondition that stays on
    std::vector<std::pair<Move, std::uint64_t>> result;
    for (const Move& m : pos.legal_moves()) result.emplace_back(m, perft(pos.after(m), depth - 1));
    return result;
}

}  // namespace chess
