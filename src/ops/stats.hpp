#pragma once
// Exact latency percentiles from raw samples (chess_load records every move),
// and the error-budget arithmetic of docs/ops/slo.md.
//
// p99 = the latency that 99% of requests beat. "Nearest rank" on the sorted
// samples: the smallest value with at least p% of the samples at or below it.
// Averages hide the tail; the tail is what users notice (and with 40 moves
// per game, a 1-in-100 slow move hits a third of all games).

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace chess::ops {

// `sorted` ascending; p in [0, 100]. 0 for no samples.
inline double percentile(const std::vector<double>& sorted, double p) {
    // BEGIN SOLUTION(track12): Nearest rank: rank = ceil(p/100 * n), clamped to 1..n; return sorted[rank - 1]. (p = 0 -> the minimum, p = 100 -> the maximum.)
    if (sorted.empty()) return 0;
    const auto n = sorted.size();
    auto rank = static_cast<std::size_t>(std::ceil(p / 100.0 * static_cast<double>(n)));
    rank = std::clamp<std::size_t>(rank, 1, n);
    return sorted[rank - 1];
    // STUB (void)sorted; (void)p;
    // STUB return 0;
    // END SOLUTION
}

struct LatencySummary {
    std::size_t count = 0;
    double mean = 0, p50 = 0, p90 = 0, p99 = 0, p999 = 0, max = 0;
};

inline LatencySummary summarize(std::vector<double> samples) {
    LatencySummary s;
    if (samples.empty()) return s;
    std::sort(samples.begin(), samples.end());
    s.count = samples.size();
    double total = 0;
    for (const double v : samples) total += v;
    s.mean = total / static_cast<double>(samples.size());
    s.p50 = percentile(samples, 50);
    s.p90 = percentile(samples, 90);
    s.p99 = percentile(samples, 99);
    s.p999 = percentile(samples, 99.9);
    s.max = samples.back();
    return s;
}

// Error budget: with an SLO of `objective` (0.999), the fraction of `total`
// events allowed to be bad, and how much of it `bad` events used (1.0 = all).
inline double error_budget_used(double objective, double total, double bad) {
    const double allowed = (1.0 - objective) * total;
    if (allowed <= 0) return bad > 0 ? 1.0 : 0.0;
    return bad / allowed;
}

// Burn rate: how fast the budget is being spent relative to "exactly on
// budget over the SLO window". 1 = on track to use it all; 14.4 = all of a
// 30-day budget gone in 2 days. `error_ratio` = bad / total over some window.
inline double burn_rate(double objective, double error_ratio) { return error_ratio / (1.0 - objective); }

}  // namespace chess::ops
