#pragma once

#include "CoreMinimal.h"
#include "Core/UEAssistGguf.h"
#include "Core/UEAssistTuning.h"
#include "Templates/Function.h"

/** A small GGUF model that could draft tokens for the loaded model (speculative decoding). */
struct FUEAssistDraftCandidate
{
    FString Path;
    FUEAssistGgufInfo Info;
};

/** What this PC learned about one (model, draft) pair: UserSettingsDir/UEAssist/speculative.json, outside projects. */
struct FUEAssistDraftRecord
{
    // File sizes when learned: another file at either path starts from scratch.
    int64 MainSize = 0;
    int64 DraftSize = 0;
    // llama-server refused this draft for this model (vocabulary, unsupported type...): never tried again.
    bool bFailed = false;
    // Posterior mean of the per-token acceptance and its weight in verification steps (0: nothing measured yet).
    double Acceptance = 0.0;
    double Steps = 0.0;
};

/** Decision for one launch: no draft (empty path), or which one, how many tokens it drafts per step and why. */
struct FUEAssistDraftPlan
{
    FString DraftPath;
    // --spec-draft-n-max: tokens drafted per verification step (g).
    int32 DraftMax = 0;
    // VRAM reserved for the draft (weights + KV cache + compute buffer): removed from the layer budget, added to the --fit margin.
    int64 GpuMiB = 0;
    // Cost of one draft token relative to one model token (c), acceptance used (a), expected speedup E / (1 + g c).
    double CostRatio = 0.0;
    double Acceptance = 0.0;
    double Speedup = 1.0;
    // One line for the tuning reasons; empty when no usable situation or no compatible draft was found.
    FString Reason;

    bool IsEnabled() const { return !DraftPath.IsEmpty() && DraftMax > 0; }
};

/**
 * Speculative decoding with a draft model. A draft of the same vocabulary proposes g tokens; the model checks them in
 * one pass and keeps the longest agreeing prefix plus one token of its own, so the text is the model's own.
 *
 * With a per-token acceptance a and a draft token costing c model tokens:
 *   E(a, g) = 1 + a + ... + a^g = (1 - a^(g+1)) / (1 - a)   tokens per verification step
 *   S(a, g, c) = E(a, g) / (1 + g c)                          speedup
 * g maximizes S. Before any measurement a = 0.6 (low on purpose); then the rate llama-server reports
 * (draft_n_accepted / draft_n) is turned back into a and averaged with that prior.
 */
namespace UEAssist::Speculative
{
    constexpr double PriorAcceptance = 0.6;
    // Weight of the prior, in verification steps (a single short answer already outweighs it).
    constexpr double PriorSteps = 32.0;
    // Older evidence fades past this weight, so the estimate follows how the pair is used now.
    constexpr double MaxSteps = 4096.0;
    // Largest draft/model parameter ratio: at c = 1/8 and a = 0.6, g = 3 gives x1.58, and still x1.24 if the real c is
    // twice the estimate (kernel launches, sampling): the gain survives a factor-2 error on c.
    constexpr double MaxParamRatio = 1.0 / 8.0;
    // Smallest expected gain worth the VRAM and the longer load.
    constexpr double MinSpeedup = 1.2;
    constexpr int32 MaxDraftLength = 16;
    // llama.cpp accepts vocabularies whose sizes differ by up to 128 tokens (padding) and compares the texts of ids 5 and up.
    constexpr int32 MaxVocabDifference = 128;

    // E(a, g) = sum_{i=0..g} a^i: tokens produced by one verification step.
    UEASSISTEDITOR_API double ExpectedTokensPerStep(double Acceptance, int32 DraftLength);
    // S = E(a, g) / (1 + g c).
    UEASSISTEDITOR_API double Speedup(double Acceptance, int32 DraftLength, double CostRatio);
    // g in [1, MaxDraftLength] maximizing S (the smallest g on ties); OutSpeedup receives S.
    UEASSISTEDITOR_API int32 BestDraftLength(double Acceptance, double CostRatio, double& OutSpeedup);
    // Inverse of r(a, g) = (1/g) sum_{i=1..g} a^i, the accepted/drafted rate llama-server reports (increasing in a).
    UEASSISTEDITOR_API double AcceptanceFromRate(double AcceptedPerDrafted, int32 DraftLength);
    // Adds one answer's timings (draft_n, draft_n_accepted) to a record: steps-weighted mean with the prior.
    UEASSISTEDITOR_API void UpdateAcceptance(FUEAssistDraftRecord& Record, int64 Drafted, int64 Accepted, int32 DraftLength);

    // The checks llama.cpp runs before speculating: same tokenizer type, same token texts for ids [5, smaller size)
    // (hash), sizes within 128, same BOS/EOS. A flag missing from either file is not held against the pair
    // (llama-server checks again at load, and a refusal is remembered).
    UEASSISTEDITOR_API bool SameVocabulary(const FUEAssistGgufInfo& Main, const FUEAssistGgufInfo& Draft);
    // Parameter ratio from the size labels or names ("0.5B" / "14B"), otherwise the file-size ratio.
    UEASSISTEDITOR_API double ParamRatio(const FUEAssistGgufInfo& Main, const FString& MainPath, const FUEAssistGgufInfo& Draft, const FString& DraftPath);
    // c from the bandwidth model with both models on the GPU (UEAssist::Tuning::EstimateTokensPerSecond). Its 150 tok/s
    // ceiling acts as the fixed cost of a forward pass, which dominates for small drafts: c is never underestimated.
    UEASSISTEDITOR_API double CostRatio(const FUEAssistGgufInfo& Main, const FUEAssistGgufInfo& Draft);
    // KV cache of every layer for a context.
    UEASSISTEDITOR_API double KvCacheMiB(const FUEAssistGgufInfo& Model, int32 ContextSize, const FString& CacheType);
    // Draft weights + KV cache (same context as the model) + compute buffer (logits of a 512-token batch: 2 KiB per
    // vocabulary entry, plus 128 MiB).
    UEASSISTEDITOR_API double DraftVramMiB(const FUEAssistGgufInfo& Draft, int32 ContextSize, const FString& CacheType);

    // GGUF files of the model folder and of the recent list that may be drafts: at most a quarter of the model's size
    // (1/8 of the parameters at up to twice the bits per weight), not a projector, not a split part; headers read.
    // Worker thread.
    UEASSISTEDITOR_API TArray<FUEAssistDraftCandidate> FindCandidates(const FString& MainPath, int64 MainSize, const TArray<FString>& RecentModels);

    /**
     * Pure decision. Nothing is searched (FindDrafts is not called) unless llama-server has the draft options, the GPU
     * layers are automatic, no out-of-memory fallback is active, no projector is loaded and the whole model already fits
     * in VRAM with the Unreal margin. Among drafts llama.cpp would accept (SameVocabulary, text model, at most 1/8 of
     * the parameters, not refused before), the best expected gain wins if it reaches MinSpeedup and the draft fits next
     * to the whole model: the model never loses a layer to the draft.
     */
    UEASSISTEDITOR_API FUEAssistDraftPlan Plan(const FUEAssistTuningInput& Input, const FString& MainPath, bool bProjectorLoaded,
        TFunctionRef<TArray<FUEAssistDraftCandidate>()> FindDrafts, const TMap<FString, FUEAssistDraftRecord>& Records);

    // llama-server log lines in which llama.cpp refuses the draft (vocabulary, BOS/EOS, type, load).
    UEASSISTEDITOR_API bool LogBlamesDraft(const FString& LogText);
    // --fit could not keep the free VRAM asked for, so it took memory back from the model.
    UEASSISTEDITOR_API bool LogShowsFitShortfall(const FString& LogText);

    // Store (game thread).
    UEASSISTEDITOR_API FString PairKey(const FString& MainPath, const FString& DraftPath);
    UEASSISTEDITOR_API TMap<FString, FUEAssistDraftRecord> LoadRecords();
    UEASSISTEDITOR_API void MarkFailed(const FString& MainPath, const FString& DraftPath);
    UEASSISTEDITOR_API void RecordAcceptance(const FString& MainPath, const FString& DraftPath, int64 Drafted, int64 Accepted, int32 DraftLength);
    UEASSISTEDITOR_API FString GetStorePath();
    UEASSISTEDITOR_API void SetStorePathForTests(const FString& Path);
}
