/**
 * @file plan.cpp
 * @brief Reach distances by breadth-first search over one piece's moves, and
 *        following a piece through a move.
 */
#include "app/plan.hpp"

#include <array>
#include <queue>

namespace chess {

namespace {

constexpr std::array<std::pair<int, int>, 8> KnightJumps{{{1, 2}, {2, 1}, {2, -1}, {1, -2}, {-1, -2}, {-2, -1}, {-2, 1}, {-1, 2}}};
constexpr std::array<std::pair<int, int>, 8> AllDirections{{{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}}};

// The squares a `piece` standing on `here` can go to in one move on `pos`,
// ignoring checks and pins. `start` is where the piece really stands on
// `pos`; that square counts as empty, or the piece would block its own path.
std::vector<Square> one_move_squares(const Position& pos, Piece piece, Square start, Square here) {
    std::vector<Square> out;
    const auto occupied = [&](Square q) { return q != start && !pos.at(q).empty(); };
    // An enemy piece can be taken (a king can't: it only blocks).
    const auto enemy = [&](Square q) {
        return q != start && !pos.at(q).empty() && pos.at(q).color != piece.color && pos.at(q).type != PieceType::King;
    };
    const int f = file_of(here), r = rank_of(here);
    const auto add_if_free_or_enemy = [&](int ff, int rr) {
        if (!on_board(ff, rr)) return;
        const Square q = make_square(ff, rr);
        if (!occupied(q) || enemy(q)) out.push_back(q);
    };
    switch (piece.type) {
        case PieceType::Knight:
            for (auto [df, dr] : KnightJumps) add_if_free_or_enemy(f + df, r + dr);
            break;
        case PieceType::King:
            for (auto [df, dr] : AllDirections) add_if_free_or_enemy(f + df, r + dr);
            break;
        case PieceType::Bishop:
        case PieceType::Rook:
        case PieceType::Queen:
            for (std::size_t d = 0; d < AllDirections.size(); ++d) {
                const bool diagonal = d >= 4;
                if ((piece.type == PieceType::Bishop && !diagonal) || (piece.type == PieceType::Rook && diagonal)) continue;
                const auto [df, dr] = AllDirections[d];
                for (int ff = f + df, rr = r + dr; on_board(ff, rr); ff += df, rr += dr) {
                    const Square q = make_square(ff, rr);
                    if (occupied(q)) {
                        if (enemy(q)) out.push_back(q);
                        break;
                    }
                    out.push_back(q);
                }
            }
            break;
        case PieceType::Pawn: {
            const int up = piece.color == Color::White ? 1 : -1;
            const int home = piece.color == Color::White ? 1 : 6;
            if (on_board(f, r + up) && !occupied(make_square(f, r + up))) {
                out.push_back(make_square(f, r + up));
                if (r == home && !occupied(make_square(f, r + 2 * up))) out.push_back(make_square(f, r + 2 * up));
            }
            for (int df : {-1, 1})
                if (on_board(f + df, r + up) && enemy(make_square(f + df, r + up))) out.push_back(make_square(f + df, r + up));
            break;
        }
        case PieceType::None:
            break;
    }
    return out;
}

bool reached_last_rank(Piece piece, Square s) {
    return piece.type == PieceType::Pawn && rank_of(s) == (piece.color == Color::White ? 7 : 0);
}

}  // namespace

std::array<int, 64> reach_distances(const Position& pos, Square from) {
    std::array<int, 64> dist{};
    dist.fill(-1);
    if (from == NoSquare || pos.at(from).empty()) return dist;
    const Piece piece = pos.at(from);
    const auto at = [&](Square s) -> int& { return dist[static_cast<std::size_t>(s)]; };
    // Breadth-first: squares come out of the queue in order of distance, so
    // the first time a square is seen is by a shortest route.
    at(from) = 0;
    std::queue<Square> queue;
    queue.push(from);
    while (!queue.empty()) {
        const Square s = queue.front();
        queue.pop();
        for (const Square q : one_move_squares(pos, piece, from, s)) {
            if (at(q) >= 0) continue;
            at(q) = at(s) + 1;
            // After a capture the piece goes on from there; a pawn that promotes doesn't.
            if (!reached_last_rank(piece, q)) queue.push(q);
        }
    }
    return dist;
}

std::optional<int> goal_distance(const Position& pos, Square from, Square target) {
    if (from == NoSquare || target == NoSquare) return std::nullopt;
    const int d = reach_distances(pos, from)[static_cast<std::size_t>(target)];
    if (d < 0) return std::nullopt;
    return d;
}

Square follow_piece(const Position& before, Square piece, const Move& m) {
    if (piece == NoSquare) return NoSquare;
    const Color mover = before.side_to_move();
    const bool castle = m.flag == MoveFlag::CastleKing || m.flag == MoveFlag::CastleQueen;
    if (castle && before.at(piece).color == mover && !before.at(piece).empty()) {
        const int rank = rank_of(m.from);
        const bool king_side = m.flag == MoveFlag::CastleKing;
        if (piece == m.from) return make_square(king_side ? 6 : 2, rank);  // the king
        if (piece == make_square(king_side ? 7 : 0, rank)) return make_square(king_side ? 5 : 3, rank);  // the rook
        return piece;
    }
    if (piece == m.from) return m.to;
    if (piece == m.to) return NoSquare;  // captured
    if (m.flag == MoveFlag::EnPassant && piece == make_square(file_of(m.to), rank_of(m.from))) return NoSquare;
    return piece;
}

std::vector<Move> moves_toward(const Position& pos, Square piece, Square target) {
    std::vector<Move> out;
    if (piece == NoSquare || pos.at(piece).empty() || pos.at(piece).color != pos.side_to_move() || piece == target) return out;
    const std::optional<int> now = goal_distance(pos, piece, target);
    for (const Move& m : pos.legal_moves()) {
        const Square next = follow_piece(pos, piece, m);
        if (next == target) {
            out.push_back(m);
            continue;
        }
        // Moving another piece counts too, when it clears the way.
        const std::optional<int> after = goal_distance(pos.after(m), next, target);
        if (after && (!now || *after < *now)) out.push_back(m);
    }
    return out;
}

}  // namespace chess
