#include "match/sprt.hpp"

#include <algorithm>
#include <cmath>

namespace chess::match {

double elo_to_score(double elo) { return 1.0 / (1.0 + std::pow(10.0, -elo / 400.0)); }

double score_to_elo(double score) {
    score = std::clamp(score, 1e-6, 1.0 - 1e-6);  // 0% and 100% would be ±infinity
    return -400.0 * std::log10(1.0 / score - 1.0);
}

namespace {
// Per-game variance of the score around its mean x.
double variance(const WDL& wdl, double x) {
    const double n = wdl.games();
    return (wdl.wins * (1.0 - x) * (1.0 - x) + wdl.draws * (0.5 - x) * (0.5 - x) + wdl.losses * x * x) / n;
}
}  // namespace

EloEstimate estimate_elo(const WDL& wdl) {
    if (wdl.games() == 0) return {};
    const double x = wdl.score();
    const double se = std::sqrt(variance(wdl, x) / wdl.games());  // standard error of the mean score
    const double lo = score_to_elo(x - 1.96 * se), hi = score_to_elo(x + 1.96 * se);
    return {score_to_elo(x), (hi - lo) / 2};
}

SprtBounds sprt_bounds(double alpha, double beta) {
    return {std::log(beta / (1.0 - alpha)), std::log((1.0 - beta) / alpha)};
}

double sprt_llr(const WDL& wdl, double elo0, double elo1) {
    // BEGIN SOLUTION(track9): SPRT: LLR = N·(s1 − s0)·(2x − s0 − s1) / (2v), with x the mean score, v the per-game variance, s_i = elo_to_score(elo_i).
    const int n = wdl.games();
    if (n == 0) return 0;
    const double x = wdl.score();
    const double v = variance(wdl, x);
    if (v <= 0) {  // all results identical: no spread yet. Pretend one win and one loss more.
        WDL padded = wdl;
        ++padded.wins;
        ++padded.losses;
        return sprt_llr(padded, elo0, elo1);
    }
    const double s0 = elo_to_score(elo0), s1 = elo_to_score(elo1);
    return n * (s1 - s0) * (2 * x - s0 - s1) / (2 * v);
    // STUB (void)wdl; (void)elo0; (void)elo1; (void)variance;
    // STUB return 0;
    // END SOLUTION
}

SprtDecision sprt_decide(double llr, SprtBounds bounds) {
    if (llr >= bounds.upper) return SprtDecision::AcceptH1;
    if (llr <= bounds.lower) return SprtDecision::AcceptH0;
    return SprtDecision::Continue;
}

}  // namespace chess::match
