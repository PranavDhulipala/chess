/**
 * @file game.hpp
 * @brief A game: the starting position plus the moves played, with undo and
 *        game-over detection.
 *
 * Detects checkmate, stalemate, the 50-move rule, threefold repetition and
 * insufficient material.
 */
#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/position.hpp"

namespace chess {

/** @brief Who won, if anyone. */
enum class Outcome { Ongoing, WhiteWins, BlackWins, Draw };
/** @brief Why the game ended; None while it is still going. */
enum class EndReason { None, Checkmate, Stalemate, FiftyMoveRule, ThreefoldRepetition, InsufficientMaterial };

/** @brief The state of a game: its outcome and the rule that decided it. */
struct GameResult {
    Outcome outcome = Outcome::Ongoing;
    EndReason reason = EndReason::None;
    bool operator==(const GameResult&) const = default;
};
/**
 * @brief Formats a result for display.
 * @param r The result.
 * @return The PGN score plus the reason, e.g. "1-0 (checkmate)"; just "*" for an ongoing game.
 */
std::string to_string(const GameResult& r);

/**
 * @brief Judges a single position, without its history.
 *
 * Reports checkmate, stalemate, the 50-move rule or insufficient material.
 * Threefold repetition needs the history; Game::result() adds it.
 *
 * @param pos The position to judge.
 * @return The result, or an Ongoing result if none of those rules apply.
 */
GameResult game_result(const Position& pos);

/**
 * @brief A game in progress: a start position and the legal moves played from it.
 *
 * Every position along the way is kept, so undo is a pop and repetition
 * detection is a scan.
 */
class Game {
public:
    /**
     * @brief Starts a game.
     * @param start The position before the first move.
     */
    explicit Game(Position start = Position::start());

    /** @brief The current position (after the last move). */
    const Position& position() const { return positions_.back(); }
    /** @brief The position before the first move. */
    const Position& start_position() const { return positions_.front(); }
    /** @brief The moves played so far, in order. */
    std::span<const Move> moves() const { return moves_; }
    /**
     * @brief Every position of the game.
     * @return positions()[i] is the position before moves()[i]; the last one
     *         is the current position, so there is one more position than moves.
     */
    std::span<const Position> positions() const { return positions_; }

    /**
     * @brief Plays a move.
     * @param m The move.
     * @return False, changing nothing, if `m` is not legal in the current position.
     */
    bool play(const Move& m);
    /**
     * @brief Plays a move given in UCI notation ("e2e4", "e7e8q").
     * @param uci The move text.
     * @return False, changing nothing, if the text is malformed or the move is illegal.
     */
    bool play_uci(std::string_view uci);
    /**
     * @brief Plays a move given in SAN ("Nf3", "O-O", "e8=Q+").
     * @param san The move text.
     * @return False, changing nothing, if the text is malformed, ambiguous or illegal.
     */
    bool play_san(std::string_view san);

    /**
     * @brief Takes back the last move.
     * @return False if no move has been played.
     */
    bool undo();

    /**
     * @brief Judges the current position, history included.
     * @return The result; a decisive or 50-move result takes precedence over
     *         threefold repetition, which in turn takes precedence over
     *         insufficient material.
     */
    GameResult result() const;

private:
    std::vector<Position> positions_;  // positions_[i] is the position before moves_[i]
    std::vector<Move> moves_;
};

}  // namespace chess
