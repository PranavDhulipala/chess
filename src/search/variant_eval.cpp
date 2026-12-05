#include "search/variant_eval.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>

#include "core/bitboard.hpp"

namespace chess::search {

namespace {

constexpr std::size_t idx(Color c) { return static_cast<std::size_t>(c); }

// Rough values for pieces in hand (crazyhouse): a dropped piece can go
// anywhere, so a knight in hand is worth a little more than one on the board.
constexpr std::array<int, 7> HandValue{0, 110, 340, 340, 500, 950, 0};

// King of the Hill: bonus by the king's distance (in king moves) to the nearest centre square.
constexpr std::array<int, 8> HillBonus{0, 400, 160, 60, 20, 0, 0, 0};

// Three-check: bonus by checks given. Two checks given is close to a win.
constexpr std::array<int, 4> CheckBonus{0, 150, 500, 0};

int distance_to_hill(Square k) {
    int best = 8;
    for (const Square c : {27, 28, 35, 36})
        best = std::min(best, std::max(std::abs(file_of(k) - file_of(c)), std::abs(rank_of(k) - rank_of(c))));
    return best;
}

// Squares next to `c`'s king that are empty or not defended by c: how open the king is.
int king_exposure(const Position& pos, Color c) {
    const Square k = pos.king_square(c);
    if (k == NoSquare) return 0;
    int open = 0;
    for (const Square s : KingAttacks[static_cast<std::size_t>(k)])
        if (pos.at(s).empty() || pos.at(s).color != c) ++open;
    return open;
}

int koth(const Position& pos, Color c) {
    const Square k = pos.king_square(c);
    if (k == NoSquare) return 0;
    int bonus = HillBonus[static_cast<std::size_t>(distance_to_hill(k))];
    // A step onto an unattacked centre square next move is nearly decisive.
    if (distance_to_hill(k) == 1)
        for (const Square s : KingAttacks[static_cast<std::size_t>(k)])
            if (((HillSquares >> s) & 1) && !pos.is_attacked(s, ~c) && (pos.at(s).empty() || pos.at(s).color != c)) {
                bonus += 300;
                break;
            }
    return bonus;
}

int three_check(const Position& pos, Color c) {
    return CheckBonus[static_cast<std::size_t>(std::min(pos.checks_given(c), 3))] - 12 * king_exposure(pos, c);
}

int crazyhouse(const Position& pos, Color c) {
    int hand = 0;
    for (std::size_t t = 1; t < 6; ++t) hand += pos.pocket(c, static_cast<PieceType>(t)) * HandValue[t];
    // Pieces in hand are worth more against an open king: they can be dropped next to it.
    const int pieces_in_hand = hand / 100;
    return hand + 4 * pieces_in_hand * king_exposure(pos, ~c) - 8 * king_exposure(pos, c);
}

int atomic(const Position& pos, Color c) {
    const Square ours = pos.king_square(c), theirs = pos.king_square(~c);
    if (ours == NoSquare || theirs == NoSquare) return 0;
    int score = 0;
    // Our pieces next to their king can blow it up (a capture there explodes the king).
    for (const Square s : KingAttacks[static_cast<std::size_t>(theirs)]) {
        const Piece p = pos.at(s);
        if (!p.empty() && p.color != c && pos.is_attacked(s, c)) score += 60;  // their piece we can capture next to their king
    }
    // Non-pawn pieces of ours next to our own king are a liability.
    for (const Square s : KingAttacks[static_cast<std::size_t>(ours)]) {
        const Piece p = pos.at(s);
        if (!p.empty() && p.color == c && p.type != PieceType::Pawn) score -= 25;
    }
    return score;
}

int side_bonus(const Position& pos, Color c) {
    switch (pos.variant()) {
        case Variant::KingOfTheHill: return koth(pos, c);
        case Variant::ThreeCheck: return three_check(pos, c);
        case Variant::Crazyhouse: return crazyhouse(pos, c);
        case Variant::Atomic: return atomic(pos, c);
        case Variant::Standard:
        case Variant::Chess960: return 0;
    }
    return 0;
}

}  // namespace

int variant_bonus(const Position& pos) {
    const Color us = pos.side_to_move();
    return side_bonus(pos, us) - side_bonus(pos, ~us);
}

}  // namespace chess::search
