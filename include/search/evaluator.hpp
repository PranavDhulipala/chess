/**
 * @file evaluator.hpp
 * @brief Static evaluation: how good a quiet position looks, in centipawns,
 *        from the side to move's point of view.
 *
 * The search only ever talks to an Evaluator, so evaluations are
 * interchangeable: the hand-tuned PeSTO tables here, an NNUE network
 * (nnue_evaluator.hpp), or a fake in a test. Each search thread gets its own
 * clone(), so an evaluator may keep per-thread state (NNUE accumulators)
 * without locks.
 *
 * Incremental evaluators follow the search's make/unmake: the search calls
 * reset(root) once per search, push() before every do_move, push_null()
 * before every null move, and pop() after every undo. evaluate(pos) is then
 * always called with the position those calls describe. PeSTO ignores them.
 */
#pragma once

#include <memory>
#include <string_view>

#include "core/position.hpp"

namespace chess::search {

/** @brief The interface between the search and a position evaluation. */
class Evaluator {
public:
    virtual ~Evaluator() = default;

    /**
     * @brief Evaluates a position.
     * @param pos The position; inside a search, the one the push()/pop() calls describe.
     * @return Centipawns, positive if good for the side to move. Never a mate score.
     */
    virtual int evaluate(const Position& pos) const = 0;

    /** @brief A short name for reports, such as "PeSTO" or "NNUE". */
    virtual std::string_view name() const = 0;

    /**
     * @brief A copy for another search thread.
     * @return An evaluator with the same settings and fresh per-thread state.
     */
    virtual std::unique_ptr<Evaluator> clone() const = 0;

    /**
     * @brief Starts following a search from its root.
     * @param root The position the search starts from.
     */
    virtual void reset(const Position& /*root*/) {}

    /**
     * @brief Tells the evaluator a move is about to be made.
     * @param before The position before the move.
     * @param m The move.
     */
    virtual void push(const Position& /*before*/, const Move& /*m*/) {}

    /** @brief Tells the evaluator a null move (a pass) is about to be made. */
    virtual void push_null() {}

    /** @brief Takes back the last push() or push_null(). */
    virtual void pop() {}
};

/**
 * @brief PeSTO ("Piece-Square Tables Only", Ronald Friederich).
 *
 * Material plus one table per piece and square, with a middlegame and an
 * endgame value for each. The two are blended by how much material is left
 * ("tapered" eval):
 *
 *     phase = 4·queens + 2·rooks + 1·minors (24 at the start, 0 with bare kings)
 *     score = (mg · phase + eg · (24 − phase)) / 24
 *
 * So a king is told to hide in the middlegame and to centralise in the
 * endgame, smoothly, without an "is this the endgame?" switch.
 */
class PestoEvaluator final : public Evaluator {
public:
    /**
     * @brief Evaluates a position from scratch (PeSTO keeps no state).
     * @param pos The position.
     * @return Centipawns, positive if good for the side to move.
     */
    int evaluate(const Position& pos) const override;

    /** @brief "PeSTO". */
    std::string_view name() const override { return "PeSTO"; }

    /** @brief A copy (there is no per-thread state to reset). */
    std::unique_ptr<Evaluator> clone() const override { return std::make_unique<PestoEvaluator>(*this); }
};

}  // namespace chess::search
