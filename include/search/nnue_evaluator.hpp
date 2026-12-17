/**
 * @file nnue_evaluator.hpp
 * @brief The NNUE network behind the search's Evaluator interface, plus how an
 *        engine picks its evaluation at start-up.
 *
 *     Search ──Evaluator──► PestoEvaluator          (hand-tuned tables)
 *                      └──► NnueEvaluator ──► nnue::Evaluator (accumulator stack,
 *                                             one per search thread)
 *                                             └──► shared const nnue::Network
 *
 * The search calls push()/pop() around every make/unmake (see evaluator.hpp),
 * so evaluate() only runs the small dense layers on accumulators that were
 * updated with the 2-4 features a move changes.
 *
 * chess_search links chess_nnue directly: chess_nnue depends on chess_core
 * only, so chess_search still depends on nothing but the rules of chess. The
 * search loop itself sees only the Evaluator interface.
 */
#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "nnue/evaluator.hpp"
#include "nnue/network.hpp"
#include "search/evaluator.hpp"

namespace chess::search {

/**
 * @brief An NNUE network as a search Evaluator, updated incrementally.
 *
 * Owns one accumulator stack, so it belongs to one search thread; clone()
 * gives another thread its own stack over the same shared network.
 */
class NnueEvaluator final : public Evaluator {
public:
    /**
     * @brief Wraps a loaded network.
     * @param net The network, shared read-only with every clone.
     * @param label The name() reported to the user.
     * @throws std::invalid_argument If `net` is null.
     */
    explicit NnueEvaluator(std::shared_ptr<const nnue::Network> net, std::string label = "NNUE");

    /**
     * @brief Evaluates a position.
     * @param pos The position. Once reset() has been called, the accumulators
     *        are used and must describe `pos`; before that, `pos` is evaluated
     *        from scratch.
     * @return Centipawns for the side to move, clamped well inside the mate range.
     */
    int evaluate(const Position& pos) const override;

    /** @brief The label given to the constructor. */
    std::string_view name() const override { return label_; }

    /**
     * @brief An evaluator for another search thread.
     * @return A new evaluator with an empty accumulator stack over the same network.
     */
    std::unique_ptr<Evaluator> clone() const override;

    /**
     * @brief Builds the root's accumulators from scratch.
     * @param root The position the search starts from.
     */
    void reset(const Position& root) override { eval_.reset(root); }

    /**
     * @brief Pushes accumulators updated with the features `m` changes.
     * @param before The position before the move.
     * @param m The move about to be made.
     */
    void push(const Position& before, const Move& m) override;

    /** @brief Pushes a copy of the top accumulators with the side to move flipped. */
    void push_null() override { eval_.push_null(); }

    /** @brief Drops the top accumulators. */
    void pop() override { eval_.pop(); }

    /**
     * @brief Evaluates a position ignoring the accumulator stack; for tests.
     * @param pos The position.
     * @return Centipawns for the side to move, clamped like evaluate().
     */
    int evaluate_from_scratch(const Position& pos) const;

    /** @brief The underlying NNUE evaluator, for tests. */
    const nnue::Evaluator& nnue() const { return eval_; }

private:
    nnue::Evaluator eval_;
    std::string label_;
};

/** @brief The file name of the network shipped with the source, in src/search/. */
inline constexpr std::string_view DefaultNetworkName = "chess-768.nnue";

/**
 * @brief Where a network file is looked for, in order.
 *
 *     $CHESS_EVALFILE (if set, only for the default name)
 *     next to the running program, and in nnue/ there        (the app, copied by CMake)
 *     ../share/chess/nnue relative to the program          (cmake --install)
 *     the source tree's src/search                            (any program in the build tree)
 *
 * @param name The network's file name.
 * @return The candidate paths, whether or not they exist.
 */
std::vector<std::filesystem::path> network_candidates(std::string_view name = DefaultNetworkName);

/**
 * @brief Finds a network file.
 * @param name The network's file name.
 * @return The first of network_candidates(name) that is a regular file, or nullopt.
 */
std::optional<std::filesystem::path> find_network(std::string_view name = DefaultNetworkName);

/** @brief What an engine is asked to evaluate with (the app's NNUE setting). */
struct EvalChoice {
    // Off by default: the bundled network loses to PeSTO in our matches.
    bool use_nnue = false;
    std::string eval_file;  // a path, or a bare name looked up as above; empty: the bundled network
};

/** @brief The evaluator make_evaluator() built, and what it is. */
struct EvalSetup {
    std::unique_ptr<Evaluator> evaluator;  // never null
    bool nnue = false;                     // false: PeSTO (asked for, or the fallback)
    std::string description;               // "NNUE (<file>)", "PeSTO", or "PeSTO: <why NNUE failed>"
};

/**
 * @brief Builds the evaluator an EvalChoice asks for.
 * @param choice PeSTO or NNUE, and which network file.
 * @return The evaluator. Never fails: if the network can't be found or
 *         loaded, it falls back to PeSTO and says why in `description`.
 */
EvalSetup make_evaluator(const EvalChoice& choice);

}  // namespace chess::search
