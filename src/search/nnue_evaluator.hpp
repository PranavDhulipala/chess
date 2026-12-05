#pragma once
// The NNUE network of track 10 behind the search's Evaluator interface
// (track 9), plus how an engine picks its evaluation at start-up.
//
//   Search ──Evaluator──► PestoEvaluator          (hand-tuned tables)
//                    └──► NnueEvaluator ──► nnue::Evaluator (accumulator stack,
//                                           one per search thread)
//                                           └──► shared const nnue::Network
//
// The search calls push()/pop() around every make/unmake (see evaluator.hpp),
// so evaluate() only runs the small dense layers on accumulators that were
// updated with the 2-4 features a move changes.
//
// Why chess_search links chess_nnue (instead of an adapter library): chess_nnue
// depends on chess_core only, so chess_search still depends on nothing but
// the rules of chess; and the UCI server must be able to build an NNUE
// evaluator from "setoption name EvalFile", which a separate adapter library
// could only offer through an injected factory. The search loop itself still
// sees only the Evaluator interface.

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

class NnueEvaluator final : public Evaluator {
public:
    // Throws std::invalid_argument if `net` is null.
    explicit NnueEvaluator(std::shared_ptr<const nnue::Network> net, std::string label = "NNUE");

    // Inside a search (after reset()): the incremental accumulators, which
    // must describe `pos`. Outside one: from scratch. Clamped below mate scores.
    int evaluate(const Position& pos) const override;
    std::string_view name() const override { return label_; }
    std::unique_ptr<Evaluator> clone() const override;

    void reset(const Position& root) override { eval_.reset(root); }
    void push(const Position& before, const Move& m) override;  // variants: a null frame
    void push_null() override { eval_.push_null(); }
    void pop() override { eval_.pop(); }

    // For tests: the same position evaluated from scratch.
    int evaluate_from_scratch(const Position& pos) const;
    const nnue::Evaluator& nnue() const { return eval_; }

private:
    nnue::Evaluator eval_;
    std::string label_;
};

// The network shipped in data/nnue/.
inline constexpr std::string_view DefaultNetworkName = "chesscpp-768.nnue";

// Where a network file named `name` is looked for, in order:
//   $CHESSCPP_EVALFILE (if set, only for the default name)
//   next to the running program, and in nnue/ there        (the app, copied by CMake)
//   ../share/chesscpp/nnue relative to the program          (cmake --install)
//   the source tree's data/nnue                             (any program in the build tree)
std::vector<std::filesystem::path> network_candidates(std::string_view name = DefaultNetworkName);
// The first candidate that exists.
std::optional<std::filesystem::path> find_network(std::string_view name = DefaultNetworkName);

// What an engine is asked to evaluate with (UCI: UseNNUE, EvalFile).
struct EvalChoice {
    // Off by default: the bundled network loses to PeSTO (docs/labs/track09.md, section 6).
    bool use_nnue = false;
    std::string eval_file;  // a path, or a bare name looked up as above; empty: the bundled network
};

struct EvalSetup {
    std::unique_ptr<Evaluator> evaluator;  // never null
    bool nnue = false;                     // false: PeSTO (asked for, or the fallback)
    std::string description;               // "NNUE (<file>)", "PeSTO", or "PeSTO: <why NNUE failed>"
};

// Never fails: if the network can't be found or loaded, falls back to PeSTO
// and says why in `description`.
EvalSetup make_evaluator(const EvalChoice& choice);

}  // namespace chess::search
