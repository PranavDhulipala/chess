#include "nnue/features.hpp"

namespace chess::nnue {

FeatureList active_features(const Position& pos, Color perspective) {
    FeatureList list;
    for (Square s = 0; s < 64; ++s) {
        const Piece p = pos.at(s);
        if (!p.empty() && list.size < MaxActive) list.indices[static_cast<std::size_t>(list.size++)] = feature_index(perspective, p, s);
    }
    return list;
}

DirtyPieces dirty_pieces(const Position& before, const Move& m) {
    DirtyPieces d;
    auto add = [&](Piece p, Square s) { d.added[static_cast<std::size_t>(d.n_added++)] = {p, s}; };
    auto remove = [&](Piece p, Square s) { d.removed[static_cast<std::size_t>(d.n_removed++)] = {p, s}; };

    // BEGIN SOLUTION(track10): List the pieces a move removes and adds: the mover, a capture (en passant too), a promotion, the castling rook.
    const Piece moving = before.at(m.from);
    const Color us = moving.color;
    const int rank = rank_of(m.from);

    remove(moving, m.from);
    add(m.flag == MoveFlag::Promotion ? Piece{m.promotion, us} : moving, m.to);

    if (m.flag == MoveFlag::EnPassant) {
        remove(Piece{PieceType::Pawn, ~us}, make_square(file_of(m.to), rank));
    } else if (const Piece captured = before.at(m.to); !captured.empty()) {
        remove(captured, m.to);
    } else if (m.flag == MoveFlag::CastleKing) {
        remove(Piece{PieceType::Rook, us}, make_square(7, rank));
        add(Piece{PieceType::Rook, us}, make_square(5, rank));
    } else if (m.flag == MoveFlag::CastleQueen) {
        remove(Piece{PieceType::Rook, us}, make_square(0, rank));
        add(Piece{PieceType::Rook, us}, make_square(3, rank));
    }
    // STUB (void)before; (void)m; (void)add; (void)remove;
    // END SOLUTION
    return d;
}

FeatureDelta feature_delta(const DirtyPieces& dirty, Color perspective) {
    FeatureDelta f;
    for (int i = 0; i < dirty.n_added; ++i) {
        const auto& e = dirty.added[static_cast<std::size_t>(i)];
        f.added[static_cast<std::size_t>(f.n_added++)] = feature_index(perspective, e.piece, e.square);
    }
    for (int i = 0; i < dirty.n_removed; ++i) {
        const auto& e = dirty.removed[static_cast<std::size_t>(i)];
        f.removed[static_cast<std::size_t>(f.n_removed++)] = feature_index(perspective, e.piece, e.square);
    }
    return f;
}

}  // namespace chess::nnue
