#pragma once
// The NNUE evaluator (track 10): what a search calls.
//
// Two ways to use it:
//
//   1. From scratch, for one position (tools, tests, Python):
//        nnue::Evaluator eval(network);
//        int cp = eval.evaluate(pos);      // centipawns, side to move's view
//
//   2. Incrementally, inside a search (the "efficiently updatable" in NNUE):
//        eval.reset(root);                 // once per search
//        ...
//        eval.push(pos, move);             // BEFORE pos.make_move(move)
//        pos.make_move(move);
//        int cp = eval.evaluate_incremental();
//        pos.undo_move(move, undo);
//        eval.pop();
//      push() updates a copy of the parent's accumulators with the 2-4
//      features the move changes instead of summing all ~32 pieces.
//
// An Evaluator owns its accumulator stack: use one per search thread. The
// Network is immutable and shared (std::shared_ptr<const Network>).

#include <array>
#include <memory>
#include <string_view>
#include <vector>

#include "core/position.hpp"
#include "nnue/layout.hpp"
#include "nnue/network.hpp"

namespace chess::nnue {

enum class Backend {
    Auto,    // the fastest one this CPU supports
    Scalar,  // portable C++
    Avx2,    // x86-64 AVX2 intrinsics
};
std::string_view to_string(Backend b);
// Is this backend compiled in *and* supported by this CPU? (Auto: always.)
bool backend_available(Backend b);
// Every concrete backend that is available here (Scalar first).
std::vector<Backend> available_backends();
// The kernels of a concrete, available backend.
const Kernels& kernels_for(Backend b);

// Two accumulators, one per perspective, indexed by perspective_index(Color).
struct Accumulator {
    alignas(64) std::array<std::array<std::int16_t, Hidden>, 2> values;
};

// Network output -> centipawns.
constexpr int to_centipawns(std::int32_t raw) { return raw * OutputScale / (QA * QB); }

class Evaluator {
public:
    // Throws std::invalid_argument if `net` is null or the backend isn't available.
    explicit Evaluator(std::shared_ptr<const Network> net, Backend backend = Backend::Auto);

    Backend backend() const { return backend_; }
    const Network& network() const { return *net_; }
    const std::shared_ptr<const Network>& network_ptr() const { return net_; }

    // From scratch. Centipawns from the side to move's point of view.
    int evaluate(const Position& pos) const { return to_centipawns(evaluate_raw(pos)); }
    std::int32_t evaluate_raw(const Position& pos) const;
    // The accumulators of a position, computed from scratch ("refresh").
    void refresh(const Position& pos, Accumulator& acc) const;

    // Incremental (see the top of this file).
    void reset(const Position& root);
    void push(const Position& before, const Move& m);
    // A null move (the search's "pass"): same pieces, the other side to move.
    void push_null();
    void pop();
    int evaluate_incremental() const { return to_centipawns(evaluate_incremental_raw()); }
    std::int32_t evaluate_incremental_raw() const;
    const Accumulator& current() const { return stack_.back().acc; }
    std::size_t depth() const { return stack_.size(); }

private:
    struct Frame {
        Accumulator acc;
        Color side_to_move;
    };
    std::int32_t propagate(const Accumulator& acc, Color stm) const;

    std::shared_ptr<const Network> net_;
    Backend backend_;
    const Kernels* kernels_;
    std::vector<Frame> stack_;
};

}  // namespace chess::nnue
