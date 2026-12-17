/**
 * @file strategy.hpp
 * @brief Strategies: a plan for one side made of building blocks, so an idea
 *        the engine would never play ("hunt their queen first", "develop the
 *        rooks before the knights") can be played out and its cost measured.
 *
 * A strategy is a list of steps. Each step has rules:
 *   goals        something to make progress on (Reach, Capture, Approach,
 *                Castle, Fuzzy). The step ends when all its goals are done
 *                or failed, or after its number of moves.
 *   constraints  something that's not allowed (Keep, Only). They hold for
 *                the whole step; `always` holds for the whole strategy.
 *
 * Every rule comes down to one question each turn: which legal moves follow
 * it? strategy_moves() answers it; the engine then plays the best of those
 * moves (UCI "go searchmoves"), and the coach says what that costs.
 *
 * Pieces are named by the square they stood on when the strategy was made,
 * and followed through the game from there (follow_piece in plan.hpp).
 *
 * Each side can have its own strategy at the same time (GameController keeps
 * one per colour).
 *
 * No Qt, no engine, no language model: pure functions on Position, tested in
 * tests/app/strategy_tests.cpp. The language model (src/llm) only
 * translates words into these.
 */
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "core/position.hpp"

namespace chess {

/** @brief A set of piece types, as bits: type_bit(PieceType::Rook) | type_bit(PieceType::Pawn). */
using PieceTypes = std::uint8_t;
/** @brief The set holding only `t`. */
constexpr PieceTypes type_bit(PieceType t) { return static_cast<PieceTypes>(1u << static_cast<unsigned>(t)); }
/** @brief Whether `set` holds `t`. */
constexpr bool has_type(PieceTypes set, PieceType t) { return (set & type_bit(t)) != 0; }
/** @brief Every piece type. */
constexpr PieceTypes AllPieceTypes = type_bit(PieceType::Pawn) | type_bit(PieceType::Knight) | type_bit(PieceType::Bishop) |
                                     type_bit(PieceType::Rook) | type_bit(PieceType::Queen) | type_bit(PieceType::King);
/** @brief Knights, bishops, rooks and queens. */
constexpr PieceTypes PiecesNotPawns = AllPieceTypes & ~type_bit(PieceType::Pawn) & ~type_bit(PieceType::King);

/** @brief The building blocks of a strategy: goals, then constraints. Rule says which fields each one uses. */
enum class RuleKind {
    // Goals
    Reach,     // get our `piece` to `square`
    Capture,   // take their `piece`, with pieces of `types`
    Approach,  // bring `count` of our pieces of `types` within `radius` of `square`,
               // or of their `piece` if set (their king: "attack the king")
    Castle,    // castle: `castle` = 1 king side, 2 queen side, 0 either
    Fuzzy,     // an idea the blocks can't say: a judge picks the moves that fit `idea`
    // Constraints
    Keep,      // our `piece` never moves
    Only,      // only our pieces of `types` move
};

/** @brief Whether a rule kind is a goal (something to make progress on) rather than a constraint. */
constexpr bool is_goal(RuleKind k) { return k != RuleKind::Keep && k != RuleKind::Only; }

/** @brief One goal or constraint. Only the fields its kind uses matter. */
struct Rule {
    RuleKind kind = RuleKind::Reach;
    Square piece = NoSquare;          // Reach, Keep: ours; Capture, Approach: theirs
    Square square = NoSquare;         // Reach: the target; Approach: the area's centre (if no piece)
    PieceTypes types = AllPieceTypes; // Capture: who hunts; Approach: who goes; Only: who may move
    int radius = 1;                   // Approach
    int count = 2;                    // Approach: done when this many are there
    int castle = 0;                   // Castle: 0 either wing, 1 king side, 2 queen side
    std::string idea{};               // Fuzzy
};

/** @brief One stage of a strategy: rules that apply together. */
struct Step {
    std::string label;          // a few words, for people: "Rooks out first"
    std::vector<Rule> rules;
    int moves = 0;              // our moves this step lasts at most (0: until its goals are done)
};

/** @brief A plan for one side: constraints for the whole plan, and steps played in order. */
struct Strategy {
    Color side = Color::White;
    std::string text;           // what the person asked for, in their words
    std::string summary;        // what it means, in plain words (the planner writes it)
    std::vector<Rule> always;   // constraints for every step, and after the last one until cleared
    std::vector<Step> steps;
    std::size_t ply = 0;        // the number of moves played when it was made
};

/**
 * @brief Checks a strategy against the position it is made in.
 *
 * Checks that every piece is there and on the right side, that targets can
 * be reached at all, that steps aren't empty, that goals don't need pieces
 * an Only rule forbids to move, and the like.
 * @param s The strategy.
 * @param pos The position it is made in.
 * @return What's wrong with it, in plain words; empty if it can be played.
 */
std::vector<std::string> validate(const Strategy& s, const Position& pos);

/**
 * @brief A rule in plain words: "get the rook on a1 to a3".
 * @param r The rule.
 * @param pos The position it was made in; pieces are named as they stand there.
 * @return The description, not capitalised.
 */
std::string describe(const Rule& r, const Position& pos);
/**
 * @brief A whole strategy in plain words, one line per `always` rule and per
 *        step: "1. Rooks out first: Get the rook on a1 to a3."
 * @param s The strategy.
 * @param pos The position it was made in; pieces are named as they stand there.
 * @return The description, each line ending in a newline.
 */
std::string describe(const Strategy& s, const Position& pos);

/** @brief Where a rule stands: still to do, done, or impossible now (its piece is gone, castling rights lost). */
enum class RuleStatus { Active, Done, Failed };

/** @brief How far a strategy has got in a game (see track_strategy()). */
struct StrategyState {
    std::size_t step = 0;             // the current step; steps.size() once finished
    int step_moves = 0;               // our moves played in the current step
    std::vector<RuleStatus> status;   // the current step's rules
    std::vector<Square> always_squares;  // where each `always` rule's piece is now
    std::vector<Square> squares;      // where each current-step rule's piece is now (NoSquare: gone)
    /** @brief Whether every step of `s` is over. */
    bool finished(const Strategy& s) const { return step >= s.steps.size(); }
};

/**
 * @brief Replays a game from the moment a strategy was made, following its
 *        pieces and moving on from step to step.
 * @param s The strategy; replay starts at positions[s.ply].
 * @param positions The game's positions; positions[i] is the position before
 *        moves[i], as in Game, with one more at the end.
 * @param moves The game's moves.
 * @return The state after the last move; a fresh state if s.ply is past the game.
 */
StrategyState track_strategy(const Strategy& s, std::span<const Position> positions, std::span<const Move> moves);

/** @brief What strategy_moves() found, and so what its move list means. */
enum class StrategyMode {
    Free,       // not this side's turn, or finished with no `always` rules: any move
    Following,  // `moves` follow the current step's goals
    Stuck,      // no move helps any goal now: `moves` only keep the constraints
    Broken,     // the constraints leave no legal move: any move
    Judging,    // a Fuzzy goal waits for the judge: `moves` keep the constraints meanwhile
};

/** @brief The moves a strategy allows in a position. */
struct StrategyMoves {
    StrategyMode mode = StrategyMode::Free;
    std::vector<Move> moves;  // empty: any legal move
};

/**
 * @brief The legal moves that follow a strategy now.
 *
 * The moves that keep the constraints and make progress on some active goal
 * of the current step; if none makes progress, just the moves that keep the
 * constraints (Stuck).
 * @param s The strategy.
 * @param state Its state in the game (track_strategy()).
 * @param pos The current position.
 * @param judged The judge's answer for the active Fuzzy goal here; nullptr if none yet.
 * @return The mode and the moves; mode Free if it is not the strategy's side to move.
 */
StrategyMoves strategy_moves(const Strategy& s, const StrategyState& state, const Position& pos,
                             const std::vector<Move>* judged = nullptr);

/**
 * @brief The Fuzzy goal the current step waits on, for asking the judge.
 * @param s The strategy.
 * @param state Its state in the game.
 * @return The first active Fuzzy rule of the current step, or nullptr. Points into `s`.
 */
const Rule* active_fuzzy(const Strategy& s, const StrategyState& state);

/**
 * @brief The legal moves that keep the strategy's constraints (`always`
 *        and the current step's).
 * @param s The strategy.
 * @param state Its state in the game.
 * @param pos The current position.
 * @return The moves; empty if the constraints leave no legal move.
 */
std::vector<Move> constrained_moves(const Strategy& s, const StrategyState& state, const Position& pos);

}  // namespace chess
