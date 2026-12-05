#include "nnue/evaluator.hpp"

#include <cassert>
#include <stdexcept>
#include <string>

#include "nnue/cpu.hpp"
#include "nnue/features.hpp"

namespace chess::nnue {

namespace {

constexpr Kernels ScalarKernels{"scalar", detail::update_scalar, detail::propagate_scalar};
#if defined(CHESSCPP_NNUE_HAS_AVX2)
constexpr Kernels Avx2Kernels{"avx2", detail::update_avx2, detail::propagate_avx2};
#endif

}  // namespace

std::string_view to_string(Backend b) {
    switch (b) {
        case Backend::Auto: return "auto";
        case Backend::Scalar: return "scalar";
        case Backend::Avx2: return "avx2";
    }
    return "?";
}

bool backend_available(Backend b) {
    switch (b) {
        case Backend::Auto:
        case Backend::Scalar: return true;
        case Backend::Avx2:
#if defined(CHESSCPP_NNUE_HAS_AVX2)
            return cpu_features().avx2;
#else
            return false;
#endif
    }
    return false;
}

std::vector<Backend> available_backends() {
    std::vector<Backend> out{Backend::Scalar};
    if (backend_available(Backend::Avx2)) out.push_back(Backend::Avx2);
    return out;
}

const Kernels& kernels_for(Backend b) {
    // BEGIN SOLUTION(track10): Runtime dispatch: pick the kernel table for the backend (Auto: AVX2 if the CPU has it, else scalar).
    if (b == Backend::Auto) b = backend_available(Backend::Avx2) ? Backend::Avx2 : Backend::Scalar;
    if (!backend_available(b)) throw std::invalid_argument("NNUE backend not available here: " + std::string(to_string(b)));
#if defined(CHESSCPP_NNUE_HAS_AVX2)
    if (b == Backend::Avx2) return Avx2Kernels;
#endif
    return ScalarKernels;
    // STUB if (b == Backend::Avx2) throw std::invalid_argument("AVX2 dispatch not written yet");
    // STUB return ScalarKernels;
    // END SOLUTION
}

Evaluator::Evaluator(std::shared_ptr<const Network> net, Backend backend)
    : net_(std::move(net)), backend_(backend), kernels_(&kernels_for(backend)) {
    if (!net_) throw std::invalid_argument("nnue::Evaluator: null network");
    if (backend_ == Backend::Auto) backend_ = kernels_ == &kernels_for(Backend::Scalar) ? Backend::Scalar : Backend::Avx2;
    stack_.reserve(256);  // deeper than any search: push() never reallocates in practice
}

void Evaluator::refresh(const Position& pos, Accumulator& acc) const {
    for (const Color perspective : {Color::White, Color::Black}) {
        const FeatureList features = active_features(pos, perspective);
        kernels_->update(net_->ft_bias.data(), acc.values[static_cast<std::size_t>(perspective_index(perspective))].data(),
                         net_->ft_weights.data(), features.indices.data(), features.size, nullptr, 0);
    }
}

std::int32_t Evaluator::propagate(const Accumulator& acc, Color stm) const {
    const auto us = static_cast<std::size_t>(perspective_index(stm));
    return kernels_->propagate(net_->view(), acc.values[us].data(), acc.values[1 - us].data());
}

std::int32_t Evaluator::evaluate_raw(const Position& pos) const {
    Accumulator acc;
    refresh(pos, acc);
    return propagate(acc, pos.side_to_move());
}

void Evaluator::reset(const Position& root) {
    stack_.clear();
    stack_.emplace_back();
    refresh(root, stack_.back().acc);
    stack_.back().side_to_move = root.side_to_move();
}

void Evaluator::push(const Position& before, const Move& m) {
    assert(!stack_.empty() && "call reset() first");
    // BEGIN SOLUTION(track10): Incremental update: the child's accumulators = the parent's + the features the move adds - the ones it removes, per perspective.
    const DirtyPieces dirty = dirty_pieces(before, m);
    stack_.emplace_back();  // may reallocate: take references only after this line
    const Frame& parent = stack_[stack_.size() - 2];
    Frame& child = stack_.back();
    for (const Color perspective : {Color::White, Color::Black}) {
        const auto p = static_cast<std::size_t>(perspective_index(perspective));
        const FeatureDelta d = feature_delta(dirty, perspective);
        kernels_->update(parent.acc.values[p].data(), child.acc.values[p].data(), net_->ft_weights.data(),
                         d.added.data(), d.n_added, d.removed.data(), d.n_removed);
    }
    child.side_to_move = ~parent.side_to_move;
    // STUB (void)before; (void)m;
    // STUB stack_.push_back(stack_.back());
    // END SOLUTION
}

void Evaluator::pop() {
    assert(stack_.size() > 1 && "pop() without push()");
    stack_.pop_back();
}

std::int32_t Evaluator::evaluate_incremental_raw() const {
    assert(!stack_.empty() && "call reset() first");
    return propagate(stack_.back().acc, stack_.back().side_to_move);
}

}  // namespace chess::nnue
