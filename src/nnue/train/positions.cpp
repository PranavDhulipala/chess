/**
 * @file positions.cpp
 * @brief Random-game positions.
 */
#include "nnue/train/positions.hpp"

namespace chess::nnue::train {

std::vector<Position> random_positions(std::size_t count, Rng& rng, int max_plies) {
    std::vector<Position> out;
    out.reserve(count);
    while (out.size() < count) {
        Position pos = Position::start();
        const int plies = rng.range(8, max_plies);
        for (int ply = 0; ply < plies && out.size() < count; ++ply) {
            MoveList moves;
            pos.generate(moves);
            if (moves.empty()) break;
            pos.make_move(moves[static_cast<std::size_t>(rng.below(moves.size()))]);
            out.push_back(pos);
        }
    }
    return out;
}

}  // namespace chess::nnue::train
