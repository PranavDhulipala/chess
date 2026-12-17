/**
 * @file labels.cpp
 * @brief The material + piece-square labeller (all integer arithmetic).
 */
#include "nnue/train/labels.hpp"

#include <algorithm>
#include <array>

namespace chess::nnue::train {

namespace {

constexpr std::array<int, 7> PieceValue{0, 100, 320, 330, 500, 900, 0};  // indexed by PieceType

// The bonus of a piece of type t on (file, rank), rank counted from its owner's side.
constexpr int square_bonus(PieceType t, int file, int rank) {
    const int centre = std::min(file, 7 - file) + std::min(rank, 7 - rank);
    switch (t) {
        case PieceType::Pawn: return 6 * rank;
        case PieceType::Knight: return 6 * centre - 20;
        case PieceType::Bishop: return 3 * centre;
        case PieceType::Queen: return centre;
        case PieceType::King: return -4 * centre;
        default: return 0;
    }
}

}  // namespace

int material_pst_eval(const Position& pos) {
    int white = 0;
    for (Square s = 0; s < 64; ++s) {
        const Piece p = pos.at(s);
        if (p.empty()) continue;
        // Black's ranks are mirrored, so its pawns also "advance upwards".
        const int rank = p.color == Color::White ? rank_of(s) : 7 - rank_of(s);
        const int value = PieceValue[static_cast<std::size_t>(p.type)] + square_bonus(p.type, file_of(s), rank);
        white += p.color == Color::White ? value : -value;
    }
    return pos.side_to_move() == Color::White ? white : -white;
}

}  // namespace chess::nnue::train
