#include "core/game.hpp"

#include <algorithm>
#include <format>
#include <utility>

#include "core/notation.hpp"

namespace chess {

std::string to_string(const GameResult& r) {
    const char* score = "*";
    switch (r.outcome) {
        case Outcome::WhiteWins: score = "1-0"; break;
        case Outcome::BlackWins: score = "0-1"; break;
        case Outcome::Draw: score = "1/2-1/2"; break;
        case Outcome::Ongoing: break;
    }
    const char* why = "";
    switch (r.reason) {
        case EndReason::Checkmate: why = "checkmate"; break;
        case EndReason::Stalemate: why = "stalemate"; break;
        case EndReason::FiftyMoveRule: why = "50-move rule"; break;
        case EndReason::ThreefoldRepetition: why = "threefold repetition"; break;
        case EndReason::InsufficientMaterial: why = "insufficient material"; break;
        case EndReason::None:
            if (r.variant != VariantEnd::None) return std::format("{} ({})", score, to_string(r.variant));
            return score;
    }
    return std::format("{} ({})", score, why);
}

GameResult game_result(const Position& pos) {
    if (pos.variant() != Variant::Standard) {
        Color winner = Color::White;
        if (const VariantEnd why = pos.variant_end(&winner); why != VariantEnd::None)
            return {winner == Color::White ? Outcome::WhiteWins : Outcome::BlackWins, EndReason::None, why};
    }
    MoveList moves;
    pos.generate(moves);
    if (moves.empty()) {
        if (!pos.in_check()) return {Outcome::Draw, EndReason::Stalemate};
        return {pos.side_to_move() == Color::White ? Outcome::BlackWins : Outcome::WhiteWins, EndReason::Checkmate};
    }
    if (pos.halfmove_clock() >= 100) return {Outcome::Draw, EndReason::FiftyMoveRule};
    if (pos.insufficient_material()) return {Outcome::Draw, EndReason::InsufficientMaterial};
    return {};
}

Game::Game(Position start) { positions_.push_back(std::move(start)); }

bool Game::play(const Move& m) {
    const auto legal = position().legal_moves();
    if (std::ranges::find(legal, m) == legal.end()) return false;
    positions_.push_back(position().after(m));
    moves_.push_back(m);
    return true;
}

bool Game::play_uci(std::string_view uci) {
    const auto m = parse_uci(position(), uci);
    return m && play(*m);
}

bool Game::play_san(std::string_view san) {
    const auto m = parse_san(position(), san);
    return m && play(*m);
}

bool Game::undo() {
    if (moves_.empty()) return false;
    moves_.pop_back();
    positions_.pop_back();
    return true;
}

GameResult Game::result() const {
    const Position& pos = position();
    if (pos.variant() != Variant::Standard) {  // track 13: game_result, plus repetition
        const GameResult r = game_result(pos);
        if (r.outcome != Outcome::Ongoing && r.reason != EndReason::InsufficientMaterial) return r;
        const auto repeats = std::ranges::count_if(positions_, [&](const Position& p) { return p.same_position(pos); });
        if (repeats >= 3) return {Outcome::Draw, EndReason::ThreefoldRepetition};
        return r;
    }
    if (pos.legal_moves().empty()) {
        if (!pos.in_check()) return {Outcome::Draw, EndReason::Stalemate};
        return {pos.side_to_move() == Color::White ? Outcome::BlackWins : Outcome::WhiteWins, EndReason::Checkmate};
    }
    if (pos.halfmove_clock() >= 100) return {Outcome::Draw, EndReason::FiftyMoveRule};
    const auto repeats = std::ranges::count_if(positions_, [&](const Position& p) { return p.same_position(pos); });
    if (repeats >= 3) return {Outcome::Draw, EndReason::ThreefoldRepetition};
    if (pos.insufficient_material()) return {Outcome::Draw, EndReason::InsufficientMaterial};
    return {};
}

}  // namespace chess
