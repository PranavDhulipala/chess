#include "search/nnue_evaluator.hpp"

#include <algorithm>
#include <cstdlib>
#include <stdexcept>
#include <system_error>

#include "search/score.hpp"
#include "search/variant_eval.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace chess::search {

namespace {

// Keep evaluations well away from mate scores: a wild network output must
// never look like a mate to the search.
constexpr int MaxEval = MateBound - 1000;

int clamp_eval(int cp) { return std::clamp(cp, -MaxEval, MaxEval); }

// The directory of the running executable (empty if unknown).
std::filesystem::path executable_dir() {
    std::error_code ec;
#ifdef _WIN32
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (n == 0) return {};
        if (n < buffer.size()) {
            buffer.resize(n);
            break;
        }
        buffer.resize(buffer.size() * 2);
    }
    return std::filesystem::path(buffer).parent_path();
#elif defined(__linux__)
    const auto exe = std::filesystem::read_symlink("/proc/self/exe", ec);
    return ec ? std::filesystem::path{} : exe.parent_path();
#else
    return {};
#endif
}

}  // namespace

NnueEvaluator::NnueEvaluator(std::shared_ptr<const nnue::Network> net, std::string label)
    : eval_(std::move(net)), label_(std::move(label)) {}

int NnueEvaluator::evaluate(const Position& pos) const {
    // Track 13: the network was trained on standard chess, and its incremental
    // update knows nothing of drops, explosions or king-takes-rook castling. In a
    // variant, evaluate from scratch and add the variant terms (push() keeps the
    // stack depth right with null frames, so the accumulators are not used).
    if (pos.variant() != Variant::Standard) [[unlikely]]
        return clamp_eval(eval_.evaluate(pos) + variant_bonus(pos));
    if (eval_.depth() == 0) return evaluate_from_scratch(pos);  // not inside a search
    return clamp_eval(eval_.evaluate_incremental());
}

void NnueEvaluator::push(const Position& before, const Move& m) {
    if (before.variant() != Variant::Standard) [[unlikely]] {
        eval_.push_null();  // depth only: evaluate() works from scratch in variants
        return;
    }
    eval_.push(before, m);
}

int NnueEvaluator::evaluate_from_scratch(const Position& pos) const { return clamp_eval(eval_.evaluate(pos)); }

std::unique_ptr<Evaluator> NnueEvaluator::clone() const {
    // A fresh accumulator stack for the new thread; the network is shared.
    return std::make_unique<NnueEvaluator>(eval_.network_ptr(), label_);
}

std::vector<std::filesystem::path> network_candidates(std::string_view name) {
    std::vector<std::filesystem::path> out;
    const std::filesystem::path file{std::string(name)};
    if (name == DefaultNetworkName) {
        if (const char* env = std::getenv("CHESSCPP_EVALFILE"); env && *env) out.emplace_back(env);
    }
    if (const auto here = executable_dir(); !here.empty()) {
        out.push_back(here / file);
        out.push_back(here / "nnue" / file);
        out.push_back(here.parent_path() / "share" / "chesscpp" / "nnue" / file);
    }
#ifdef CHESSCPP_DATA_DIR
    out.push_back(std::filesystem::path(CHESSCPP_DATA_DIR) / "nnue" / file);
#endif
    return out;
}

std::optional<std::filesystem::path> find_network(std::string_view name) {
    for (const auto& p : network_candidates(name)) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(p, ec)) return p;
    }
    return std::nullopt;
}

EvalSetup make_evaluator(const EvalChoice& choice) {
    EvalSetup out;
    if (!choice.use_nnue) {
        out.evaluator = std::make_unique<PestoEvaluator>();
        out.description = "PeSTO";
        return out;
    }
    // A path that exists is used as is; otherwise the name is looked up like the bundled network.
    std::optional<std::filesystem::path> path;
    const std::string wanted = choice.eval_file.empty() ? std::string(DefaultNetworkName) : choice.eval_file;
    std::error_code ec;
    if (std::filesystem::is_regular_file(wanted, ec)) path = std::filesystem::path(wanted);
    else path = find_network(std::filesystem::path(wanted).filename().string());

    std::string why;
    if (!path) {
        why = "network file " + wanted + " not found";
    } else if (auto net = nnue::load_network(*path); !net) {
        why = "cannot load " + path->string() + ": " + std::string(nnue::to_string(net.error()));
    } else {
        out.evaluator = std::make_unique<NnueEvaluator>(std::move(*net), "NNUE");
        out.nnue = true;
        out.description = "NNUE (" + path->filename().string() + ")";
        return out;
    }
    out.evaluator = std::make_unique<PestoEvaluator>();
    out.description = "PeSTO: " + why;
    return out;
}

}  // namespace chess::search
