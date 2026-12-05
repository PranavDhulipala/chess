#include "app/board_input.hpp"

#include <algorithm>
#include <array>
#include <format>

namespace chess {

std::vector<PocketSlot> pocket_slots(const Position& pos, Color c) {
    if (pos.variant() != Variant::Crazyhouse) return {};
    constexpr std::array<PieceType, 5> Order{PieceType::Queen, PieceType::Rook, PieceType::Bishop, PieceType::Knight,
                                             PieceType::Pawn};
    std::vector<PocketSlot> out;
    for (const PieceType t : Order) out.push_back({t, pos.pocket(c, t)});
    return out;
}

std::vector<Square> drop_targets(const Position& pos, PieceType t) {
    // BEGIN SOLUTION(track13): The legal drops of type t (the position already knows the rules: pockets, back ranks, check), as target squares.
    std::vector<Square> out;
    if (pos.variant() != Variant::Crazyhouse) return out;
    for (const Move& m : pos.legal_moves())
        if (m.is_drop() && m.dropped() == t) out.push_back(m.to);
    return out;
    // STUB (void)pos; (void)t;
    // STUB return {};
    // END SOLUTION
}

std::optional<Move> drop_move(const Position& pos, PieceType t, Square to) {
    const auto targets = drop_targets(pos, t);
    if (std::ranges::find(targets, to) == targets.end()) return std::nullopt;
    return Move::drop(t, to);
}

Square king_destination(const Move& m) {
    if (m.flag == MoveFlag::CastleKing) return make_square(6, rank_of(m.from));
    if (m.flag == MoveFlag::CastleQueen) return make_square(2, rank_of(m.from));
    return m.to;
}

std::vector<Move> moves_between(const Position& pos, Square from, Square to) {
    // BEGIN SOLUTION(track13): First the moves from `from` that land on `to` (a promotion gives four); if none, a castling whose king lands on `to`. Drops never match (they have no from square).
    std::vector<Move> exact, castling;
    for (const Move& m : pos.legal_moves()) {
        if (m.is_drop() || m.from != from) continue;
        if (m.to == to) exact.push_back(m);
        else if ((m.flag == MoveFlag::CastleKing || m.flag == MoveFlag::CastleQueen) && king_destination(m) == to)
            castling.push_back(m);
    }
    return exact.empty() ? castling : exact;
    // STUB (void)pos; (void)from; (void)to;
    // STUB return {};
    // END SOLUTION
}

std::string checks_text(const Position& pos, Color c) {
    if (pos.variant() != Variant::ThreeCheck) return {};
    return std::format("Checks: {} of 3", pos.checks_given(c));
}

}  // namespace chess
