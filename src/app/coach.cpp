#include "app/coach.hpp"

#include <cmath>
#include <format>
#include <optional>

namespace chess {

int to_centipawns(const Score& s) {
    if (!s.is_mate()) return s.value;
    if (s.value == 0) return -10'000;  // the side to move is already mated
    return s.value > 0 ? 10'000 - s.value * 10 : -10'000 - s.value * 10;
}

double win_chance(int centipawns) { return 2.0 / (1.0 + std::exp(-0.00368208 * centipawns)) - 1.0; }

std::string_view grade_name(Grade g) {
    switch (g) {
        case Grade::Best: return "Best move";
        case Grade::Good: return "Good move";
        case Grade::Inaccuracy: return "Inaccuracy";
        case Grade::Mistake: return "Mistake";
        case Grade::Blunder: return "Blunder";
    }
    return "?";
}

std::string_view grade_symbol(Grade g) {
    switch (g) {
        case Grade::Best: return "★";  // ★
        case Grade::Good: return "✓";  // ✓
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
    return Grade::Good;
}

Feedback assess_move(const Score& before, const Score& after, bool is_best) {
    const double lost = win_chance(to_centipawns(before)) - win_chance(-to_centipawns(after));
    Feedback fb{classify(lost, is_best), {}};
    if (fb.grade == Grade::Best) return fb;

    // Once a game is decided, win chance is ~±1 either way and barely moves,
    // so mates need their own rules: compare mate distances directly.
    const std::optional<int> pre = before.is_mate() ? std::optional(before.value) : std::nullopt;  // mover's view
    const std::optional<int> post = after.is_mate() ? std::optional(after.value) : std::nullopt;   // opponent's view

    if (pre && *pre < 0 && post && *post > 0 && *post < -*pre) {
        // We were getting mated anyway, but this makes it faster.
        if (*post == 1) return {Grade::Blunder, "This allows checkmate in one move!"};
        return {Grade::Mistake, std::format("This lets the opponent mate faster (mate in {} instead of {}).", *post, -*pre)};
    }
    if (pre && *pre > 0 && post != 0 && !(post && *post < 0)) {
        // We had a forced mate and let it slip.
        return {Grade::Mistake, std::format("You had a forced checkmate in {}!", *pre)};
    }
    if (!(pre && *pre < 0) && post && *post > 0) {
        // We weren't getting mated before, now we are.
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
