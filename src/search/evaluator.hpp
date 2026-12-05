#pragma once
// Evaluation (track 9): how good a quiet position looks, in centipawns, from
// the side to move's point of view.
//
// The search only ever talks to an `Evaluator`, so evaluations are
// interchangeable: the hand-tuned PeSTO tables here, an NNUE network from
// track 10 (nnue_evaluator.hpp), or a fake in a test. Each search thread gets
// its own clone(), so an evaluator may keep per-thread state (NNUE
// accumulators) without locks.
//
// Incremental evaluators follow the search's make/unmake: the search calls
// reset(root) once per search, push() *before* every do_move, push_null()
// before every null move, and pop() after every undo. evaluate(pos) is then
// always called with the position those calls describe. PeSTO ignores them.

#include <memory>
#include <string_view>

#include "core/position.hpp"

namespace chess::search {

class Evaluator {
public:
    virtual ~Evaluator() = default;
    // Centipawns, positive = good for the side to move. Never a mate score.
    virtual int evaluate(const Position& pos) const = 0;
    virtual std::string_view name() const = 0;
    // A copy for another search thread.
    virtual std::unique_ptr<Evaluator> clone() const = 0;

    virtual void reset(const Position& /*root*/) {}
    virtual void push(const Position& /*before*/, const Move& /*m*/) {}
    virtual void push_null() {}
    virtual void pop() {}
};

// PeSTO ("Piece-Square Tables Only", Ronald Friederich): material plus one
// table per piece and square, with a middlegame and an endgame value for
// each. The two are blended by how much material is left ("tapered" eval):
//
//   phase = 4·queens + 2·rooks + 1·minors (24 at the start, 0 with bare kings)
//   score = (mg · phase + eg · (24 − phase)) / 24
//
// So a king is told to hide in the middlegame and to centralise in the
// endgame, smoothly, without an "is this the endgame?" switch.
class PestoEvaluator final : public Evaluator {
public:
    int evaluate(const Position& pos) const override;
    std::string_view name() const override { return "PeSTO"; }
    std::unique_ptr<Evaluator> clone() const override { return std::make_unique<PestoEvaluator>(*this); }
};

}  // namespace chess::search
