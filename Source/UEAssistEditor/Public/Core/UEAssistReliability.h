#pragma once

#include "CoreMinimal.h"

/**
 * Evidence of one Bernoulli stream ("the agent step was valid JSON", "the tool call worked"), exponentially forgotten.
 *
 * Each observation updates alpha <- gamma * alpha + success and beta <- gamma * beta + failure; Passes is alpha and
 * Trials is alpha + beta. The Beta(1, 1) prior is added when the evidence is read (Mean, LowerBound) and is never
 * forgotten, so no evidence still means 0.5 and the posterior Beta(Passes + 1, Trials - Passes + 1) stays proper.
 * Forgetting happens per observation, not per unit of time: an unused model keeps what was learned.
 */
struct FUEAssistEvidence
{
    double Passes = 0.0;
    double Trials = 0.0;
    // Observations folded in, not forgotten: the steps of one task, or every step ever for a stored profile.
    int32 Count = 0;
};

/**
 * gamma = 0.98 per observation: an observation's weight halves every ln 2 / -ln gamma = 34.3 observations, and the
 * evidence never exceeds sum(gamma^k) = 1 / (1 - gamma) = 50 observations. The estimate follows a new llama.cpp build
 * or new settings within a few tasks (3 to 10 steps each), while 50 effective trials keep its standard error near
 * sqrt(0.9 * 0.1 / 50) = 4 points for a 90 % model.
 */
namespace UEAssist::Reliability
{
    inline constexpr double Forgetting = 0.98;
    // One-sided 95 % quantile of the standard normal law.
    inline constexpr double LowerZ = 1.6448536269514722;

    // Posterior mean with the Beta(1, 1) prior: Laplace's rule (passes + 1) / (trials + 2).
    inline double Mean(double Passes, double Trials) { return (Passes + 1.0) / (Trials + 2.0); }

    UEASSISTEDITOR_API void Observe(FUEAssistEvidence& Evidence, bool bPass, double Gamma = Forgetting);
    // Folds Newer (observed after Older) into Older exactly as if its observations had been made one by one: Older
    // decays by gamma^Newer.Count. A task's steps are therefore merged once, when it ends.
    UEASSISTEDITOR_API void Merge(FUEAssistEvidence& Older, const FUEAssistEvidence& Newer, double Gamma = Forgetting);
    // One-sided lower credible bound of the posterior (normal approximation of the Beta law), in [0, 1]: low while
    // the evidence is thin, it rises with evidence. For policies that must not trust a model on a few lucky steps.
    UEASSISTEDITOR_API double LowerBound(double Passes, double Trials, double Z = LowerZ);
    // Tool evidence of one agent step. Unset when the outcome says nothing about the model (bDeclined: the user
    // refused the call, or the level could not be written). A repeat or an error fails; with a write verification
    // (bVerified set), a write whose effect is not found fails.
    UEASSISTEDITOR_API TOptional<bool> ToolOutcome(bool bError, bool bRepeat, bool bDeclined, TOptional<bool> bVerified = TOptional<bool>());
}
