/**
 * @file coach.cpp
 * @brief Move grading: scores to win chances, grades, sacrifices and mate notes.
 */
#include "app/coach.hpp"

#include <cmath>
#include <format>
#include <optional>

#include "core/notation.hpp"

namespace chess {

int to_centipawns(const Score& s) {
    if (!s.is_mate()) return s.value;
    if (s.value == 0) return -10'000;  // the side to move is already mated
    return s.value > 0 ? 10'000 - s.value * 10 : -10'000 - s.value * 10;
}

double win_chance(int centipawns) { return 2.0 / (1.0 + std::exp(-0.00368208 * centipawns)) - 1.0; }

std::string_view grade_name(Grade g) {
    switch (g) {
        case Grade::Brilliant: return "Brilliant move";
        case Grade::Great: return "Great move";
        case Grade::Best: return "Best move";
        case Grade::Excellent: return "Excellent move";
        case Grade::Good: return "Good move";
        case Grade::Inaccuracy: return "Inaccuracy";
        case Grade::Mistake: return "Mistake";
        case Grade::Blunder: return "Blunder";
    }
    return "?";
}

std::string_view grade_symbol(Grade g) {
    switch (g) {
        case Grade::Brilliant: return "!!";
        case Grade::Great: return "!";
        case Grade::Best: return "★";
        case Grade::Excellent: return "✓";
        case Grade::Good: return "✓";
        case Grade::Inaccuracy: return "?!";
        case Grade::Mistake: return "?";
        case Grade::Blunder: return "??";
    }
    return "";
}

Grade classify(double win_chance_lost, bool is_best) {
    if (is_best) return Grade::Best;
    if (win_chance_lost >= 0.3) return Grade::Blunder;
    if (win_chance_lost >= 0.2) return Grade::Mistake;
    if (win_chance_lost >= 0.1) return Grade::Inaccuracy;
    if (win_chance_lost >= 0.03) return Grade::Good;
    return Grade::Excellent;
}

namespace {

int piece_value(PieceType t) {
    switch (t) {
        case PieceType::Pawn: return 1;
        case PieceType::Knight:
        case PieceType::Bishop: return 3;
        case PieceType::Rook: return 5;
        case PieceType::Queen: return 9;
        default: return 0;
    }
}

int material(const Position& pos, Color side) {  // side's pieces minus the other side's
    int sum = 0;
    for (Square s = 0; s < 64; ++s) {
        const Piece p = pos.at(s);
        if (!p.empty()) sum += p.color == side ? piece_value(p.type) : -piece_value(p.type);
    }
    return sum;
}

}  // namespace

bool is_sacrifice(const Position& pos, std::span<const std::string> line) {
    if (line.size() < 2) return false;  // no known reply: nothing taken yet
    const Color mover = pos.side_to_move();
    const int start = material(pos, mover);
    Position p = pos;
    std::size_t ply = 0;
    for (; ply < line.size() && ply < 4; ++ply) {
        const auto m = parse_uci(p, line[ply]);
        if (!m) return false;
        p.make_move(*m);
        // After each of the opponent's replies the mover must still be 2 pawns down.
        if (ply % 2 == 1 && start - material(p, mover) < 2) return false;
    }
    // A line cut short could hide the recapture: trust it only to 4 plies, or to mate.
    return ply == 4 || (p.legal_moves().empty() && p.in_check());
}

Grade special_grade(Grade base, bool sacrifice, double win_before, std::optional<double> gap_to_second) {
    if ((base == Grade::Best || base == Grade::Excellent) && sacrifice && win_before < 0.8 && win_before > -0.6)
        return Grade::Brilliant;
    if (base == Grade::Best && gap_to_second && *gap_to_second >= 0.2) return Grade::Great;
    return base;
}

Feedback assess_move(const Score& before, const Score& after, bool is_best) {
    const double lost = win_chance(to_centipawns(before)) - win_chance(-to_centipawns(after));
    Feedback fb{classify(lost, is_best), {}};
    if (fb.grade == Grade::Best) return fb;

    // Once a game is decided, win chance is ~±1 either way and barely moves,
    // so mates need their own rules: compare mate distances directly.
    const std::optional<int> pre = before.is_mate() ? std::optional(before.value) : std::nullopt;  // mover's view
    const std::optional<int> post = after.is_mate() ? std::optional(after.value) : std::nullopt;   // opponent's view
    const bool had_mate = pre && *pre > 0;              // the mover had a forced mate
    const bool was_getting_mated = pre && *pre < 0;
    const bool now_getting_mated = post && *post > 0;   // the opponent now mates the mover
    const bool still_mating = post && *post <= 0;       // the opponent is mated, or still getting mated

    if (was_getting_mated && now_getting_mated && *post < -*pre) {
        // We were getting mated anyway, but this makes it faster.
        if (*post == 1) return {Grade::Blunder, "This allows checkmate in one move!"};
        return {Grade::Mistake, std::format("This lets the opponent mate faster (mate in {} instead of {}).", *post, -*pre)};
    }
    if (had_mate && !still_mating) {
        return {Grade::Mistake, std::format("You had a forced checkmate in {}!", *pre)};
    }
    if (!was_getting_mated && now_getting_mated) {
        return {Grade::Blunder, std::format("This allows a forced checkmate in {}.", *post)};
    }
    return fb;
}

std::string describe_position(const Score& after) {
    if (after.is_mate()) return after.value <= 0 ? "you are delivering mate" : "you are getting mated";
    const int mine = -after.value;
    if (mine > 150) return "you are clearly better";
    if (mine > 50) return "you are slightly better";
    if (mine < -150) return "your opponent is clearly better";
    if (mine < -50) return "your opponent is slightly better";
    return "roughly equal";
}

}  // namespace chess
