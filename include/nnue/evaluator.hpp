/**
 * @file evaluator.hpp
 * @brief The NNUE evaluator: what a search calls.
 *
 * Two ways to use it:
 *
 *   1. From scratch, for one position (tools, tests):
 *        nnue::Evaluator eval(network);
 *        int cp = eval.evaluate(pos);      // centipawns, side to move's view
 *
 *   2. Incrementally, inside a search (the "efficiently updatable" in NNUE):
 *        eval.reset(root);                 // once per search
 *        ...
 *        eval.push(pos, move);             // BEFORE pos.make_move(move)
 *        pos.make_move(move);
 *        int cp = eval.evaluate_incremental();
 *        pos.undo_move(move, undo);
 *        eval.pop();
 *      push() updates a copy of the parent's accumulators with the 2-4
 *      features the move changes instead of summing all ~32 pieces.
 *
 * An Evaluator owns its accumulator stack: use one per search thread. The
 * Network is immutable and shared (std::shared_ptr<const Network>).
 */
#pragma once

#include <array>
#include <memory>
#include <string_view>
#include <vector>

#include "core/position.hpp"
#include "nnue/layout.hpp"
#include "nnue/network.hpp"

namespace chess::nnue {

/** @brief Which kernels compute the network. */
enum class Backend {
    Auto,    // the fastest one this CPU supports
    Scalar,  // portable C++
    Avx2,    // x86-64 AVX2 intrinsics
};

/** @brief The backend's name: "auto", "scalar" or "avx2". */
std::string_view to_string(Backend b);

/**
 * @brief Whether a backend is compiled in *and* supported by this CPU.
 * @param b The backend; Auto is always available.
 * @return True if kernels_for(b) won't throw.
 */
bool backend_available(Backend b);

/**
 * @brief Every concrete backend that is available here.
 * @return Scalar first, then any others; never Auto.
 */
std::vector<Backend> available_backends();

/**
 * @brief The kernels of a backend.
 * @param b The backend; Auto picks the fastest available one.
 * @return Kernels with static lifetime.
 * @throws std::invalid_argument if the backend isn't available here.
 */
const Kernels& kernels_for(Backend b);

/** @brief Two accumulators, one per perspective, indexed by perspective_index(Color). */
struct Accumulator {
    alignas(64) std::array<std::array<std::int16_t, Hidden>, 2> values;
};

/**
 * @brief Converts a raw network output to centipawns.
 * @param raw The output of evaluate_raw() or a PropagateFn.
 * @return Centipawns, from the side to move's point of view.
 */
constexpr int to_centipawns(std::int32_t raw) { return raw * OutputScale / (QA * QB); }

/**
 * @brief Evaluates positions with a network, from scratch or incrementally.
 * @note Not thread-safe: the incremental stack is per object. The network
 *       may be shared by any number of evaluators.
 */
class Evaluator {
public:
    /**
     * @brief Creates an evaluator.
     * @param net The network; shared, never modified.
     * @param backend The kernels to use; Auto picks the fastest available.
     * @throws std::invalid_argument if `net` is null or the backend isn't available.
     */
    explicit Evaluator(std::shared_ptr<const Network> net, Backend backend = Backend::Auto);

    /** @brief The backend in use; never Auto (resolved in the constructor). */
    Backend backend() const { return backend_; }
    /** @brief The network. */
    const Network& network() const { return *net_; }
    /** @brief The shared pointer to the network, to make more evaluators with it. */
    const std::shared_ptr<const Network>& network_ptr() const { return net_; }

    /**
     * @brief Evaluates a position from scratch.
     * @param pos The position.
     * @return Centipawns from the side to move's point of view.
     */
    int evaluate(const Position& pos) const { return to_centipawns(evaluate_raw(pos)); }
    /**
     * @brief Evaluates a position from scratch.
     * @param pos The position.
     * @return The raw network output (see to_centipawns()).
     */
    std::int32_t evaluate_raw(const Position& pos) const;
    /**
     * @brief Computes a position's accumulators from scratch ("refresh").
     * @param pos The position.
     * @param acc Receives both perspectives' accumulators.
     */
    void refresh(const Position& pos, Accumulator& acc) const;

    /**
     * @brief Starts incremental evaluation at the root of a search.
     * @param root The position the search starts from; the stack holds just it.
     */
    void reset(const Position& root);
    /**
     * @brief Pushes the accumulators of the position after a move.
     * @param before The position *before* `m` is played.
     * @param m A legal move in `before`.
     * @note Call reset() first.
     */
    void push(const Position& before, const Move& m);
    /** @brief Pushes a null move (the search's "pass"): same pieces, the other side to move. */
    void push_null();
    /** @brief Undoes the last push() or push_null(). */
    void pop();
    /**
     * @brief Evaluates the position on top of the stack.
     * @return Centipawns from that position's side to move's point of view.
     */
    int evaluate_incremental() const { return to_centipawns(evaluate_incremental_raw()); }
    /**
     * @brief Evaluates the position on top of the stack.
     * @return The raw network output (see to_centipawns()).
     */
    std::int32_t evaluate_incremental_raw() const;
    /** @brief The accumulators on top of the stack. */
    const Accumulator& current() const { return stack_.back().acc; }
    /** @brief The number of positions on the stack (1 right after reset()). */
    std::size_t depth() const { return stack_.size(); }

private:
    /** @brief One position on the incremental stack. */
    struct Frame {
        Accumulator acc;
        Color side_to_move;
    };
    /** @brief Runs the layers after the accumulators, with `stm`'s accumulator first. */
    std::int32_t propagate(const Accumulator& acc, Color stm) const;

    std::shared_ptr<const Network> net_;
    Backend backend_;
    const Kernels* kernels_;    // kernels_for(backend_), looked up once
    std::vector<Frame> stack_;  // [0] is the root
};

}  // namespace chess::nnue
