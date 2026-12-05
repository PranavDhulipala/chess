#pragma once
// Match statistics (track 9): Elo from a win/draw/loss count, and the SPRT
// (sequential probability ratio test) that decides "is the new version
// better?" with as few games as possible.
//
// Elo model (logistic): a rating difference d gives an expected score
//     E(d) = 1 / (1 + 10^(-d/400))
// so +100 Elo scores 64%, +10 Elo scores 51.4%.
//
// SPRT. Two hypotheses about the true difference: H0: d = elo0 (e.g. 0,
// "no better") and H1: d = elo1 (e.g. 5, "a real gain"). After each game we
// compute the log-likelihood ratio
//     LLR = ln( P(results | H1) / P(results | H0) )
// and stop as soon as it leaves [lower, upper]:
//     lower = ln(beta / (1 - alpha))    -> accept H0 (reject the patch)
//     upper = ln((1 - beta) / alpha)    -> accept H1 (accept the patch)
// alpha = false positive rate, beta = false negative rate. With
// alpha = beta = 0.05 the bounds are ±2.94.
//
// We use the normal approximation of the trinomial (win/draw/loss) model:
// with N games, mean score x and per-game variance v,
//     LLR ≈ N · (s1 − s0) · (2x − s0 − s1) / (2v),  s_i = E(elo_i)
// which is what cutechess-cli and fastchess print as "LLR".

#include <cstdint>

namespace chess::match {

struct WDL {
    int wins = 0;
    int draws = 0;
    int losses = 0;

    int games() const { return wins + draws + losses; }
    // Points per game, 0..1.
    double score() const { return games() == 0 ? 0.5 : (wins + 0.5 * draws) / games(); }
};

double elo_to_score(double elo);
double score_to_elo(double score);

struct EloEstimate {
    double elo = 0;
    double error95 = 0;  // half-width of the 95% confidence interval
};
EloEstimate estimate_elo(const WDL& wdl);

struct SprtBounds {
    double lower = 0;
    double upper = 0;
};
SprtBounds sprt_bounds(double alpha, double beta);

// Log-likelihood ratio of H1 (elo1) against H0 (elo0). 0 with no games; if
// every result is the same (zero variance), one more win and loss are assumed.
double sprt_llr(const WDL& wdl, double elo0, double elo1);

enum class SprtDecision { Continue, AcceptH0, AcceptH1 };
SprtDecision sprt_decide(double llr, SprtBounds bounds);

}  // namespace chess::match
