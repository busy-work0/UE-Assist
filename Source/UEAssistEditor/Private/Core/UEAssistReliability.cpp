#include "Core/UEAssistReliability.h"

namespace UEAssist::Reliability
{
    void Observe(FUEAssistEvidence& Evidence, bool bPass, double Gamma)
    {
        Evidence.Passes = Gamma * Evidence.Passes + (bPass ? 1.0 : 0.0);
        Evidence.Trials = Gamma * Evidence.Trials + 1.0;
        ++Evidence.Count;
    }

    void Merge(FUEAssistEvidence& Older, const FUEAssistEvidence& Newer, double Gamma)
    {
        // After n observations x_n = gamma^n x_0 + sum gamma^(n - i) o_i, and Newer (started at 0) holds the sum.
        const double Decay = FMath::Pow(Gamma, static_cast<double>(Newer.Count));
        Older.Passes = Decay * Older.Passes + Newer.Passes;
        Older.Trials = Decay * Older.Trials + Newer.Trials;
        Older.Count += Newer.Count;
    }

    double LowerBound(double Passes, double Trials, double Z)
    {
        // Beta(a, b) with a = passes + 1, b = failures + 1: mean a / n, variance a b / (n^2 (n + 1)), n = a + b.
        const double A = FMath::Max(Passes, 0.0) + 1.0;
        const double B = FMath::Max(Trials - Passes, 0.0) + 1.0;
        const double N = A + B;
        return FMath::Clamp(A / N - Z * FMath::Sqrt(A * B / (N * N * (N + 1.0))), 0.0, 1.0);
    }

    TOptional<bool> ToolOutcome(bool bError, bool bRepeat, bool bDeclined, TOptional<bool> bVerified)
    {
        if (bRepeat)
        {
            // The same call again while its result was in the transcript: the model's choice.
            return false;
        }
        if (bDeclined)
        {
            return TOptional<bool>();
        }
        if (bError)
        {
            return false;
        }
        return bVerified.IsSet() ? bVerified.GetValue() : true;
    }
}
