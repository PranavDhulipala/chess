#pragma once
// A game: the starting position plus the moves played, with undo and
// game-over detection (checkmate, stalemate, 50-move rule, repetition,
// insufficient material).

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/export.hpp"
#include "core/position.hpp"

namespace chess {

enum class Outcome { Ongoing, WhiteWins, BlackWins, Draw };
enum class EndReason { None, Checkmate, Stalemate, FiftyMoveRule, ThreefoldRepetition, InsufficientMaterial };

struct GameResult {
    Outcome outcome = Outcome::Ongoing;
    EndReason reason = EndReason::None;
    // Track 13: a variant rule ended the game (reason stays None then).
    VariantEnd variant = VariantEnd::None;
    bool operator==(const GameResult&) const = default;
};
CHESS_CORE_API std::string to_string(const GameResult& r);  // e.g. "1-0 (checkmate)", "1-0 (three checks)"

// What one position says about the game, without its history (so no
// repetitions): a variant win (king on the hill, third check, king exploded),
// checkmate, stalemate, the 50-move rule or insufficient material.
// Game::result() adds threefold repetition.
CHESS_CORE_API GameResult game_result(const Position& pos);

class CHESS_CORE_API Game {
public:
    explicit Game(Position start = Position::start());

    const Position& position() const { return positions_.back(); }
    const Position& start_position() const { return positions_.front(); }
    std::span<const Move> moves() const { return moves_; }
    // positions()[i] is the position before moves()[i]; the last one is the current position.
    std::span<const Position> positions() const { return positions_; }

    // Each returns false (and changes nothing) if the move is not legal here.
    bool play(const Move& m);
    bool play_uci(std::string_view uci);
    bool play_san(std::string_view san);

    // Takes back the last move. Returns false if there is nothing to undo.
    bool undo();

    GameResult result() const;

private:
    std::vector<Position> positions_;  // positions_[i] is the position before moves_[i]
    std::vector<Move> moves_;
};

}  // namespace chess
