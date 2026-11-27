#pragma once

#include "CoreMinimal.h"
#include "AI/UEAssistAgent.h"
#include "Core/UEAssistModelProfile.h"

/**
 * Tools shown to the agent, chosen by relevance for local models that pick the wrong tool in a long catalog.
 * Pure functions, independent of the editor and of the provider (unit-tested). The built-in agent policy uses them;
 * an extension policy can call them too.
 *
 *  - Terms: lowercase, split on non-alphanumerics, snake_case, CamelCase and digits; accents folded; a tiny French and
 *    English stop-word list; one plural and one ending removed, then a 6-letter prefix, so that "lumières"/"lumière",
 *    "deletes"/"deletion" and "intensité"/"intensity" give the same term. A short glossary adds the English term of
 *    common French editor words to a query, since the tool texts are in English.
 *  - Ranking: Okapi BM25, k1 = 1.2, b = 0.75, IDF ln(1 + (N - n + 0.5) / (n + 0.5)) (never negative), between the
 *    query (goal terms weigh 1, terms of the latest thought and observation StepWeight) and one document per tool: its
 *    name twice, its description, its parameter names, descriptions and allowed values.
 *  - Budget, from Luce's choice model: a model that picks the right tool with probability p against equally strong
 *    distractors gives each distractor a weight proportional to 1 / odds(p), odds(p) = p / (1 - p). With k tools and
 *    final_answer, the distractor mass is k / odds(p); a model trusted with all N tools (p* = 0.75) faces N / odds(p*).
 *    Equal masses, i.e. the same chance of a right choice: k = N * odds(p) / odds(p*). The size of the calibration
 *    catalog cancels out, so a reliability measured on three probe tools applies to the real catalog.
 *  - Selection: the core tools (list_actors, get_actor), every tool already called or named in the goal, a thought or
 *    an observation, and, for the goal alone and for each step so far, the k - |core| best tools of its query. The
 *    union only grows during a task: a tool once shown stays, and the instructions (and the prompt cache) change only
 *    when a tool is added. A goal that matches no tool keeps every tool.
 */
namespace UEAssist::ToolRanking
{
    inline constexpr double Bm25K1 = 1.2;
    inline constexpr double Bm25B = 0.75;
    // Tool reliability from which a local model sees every tool (Laplace estimate after 2 passes out of 2 probes).
    inline constexpr double FullCatalogReliability = 0.75;
    // Smallest catalog: the two core tools and four ranked ones.
    inline constexpr int32 MinTools = 6;
    // Terms are cut to this prefix (light stemming shared by French and English cognates).
    inline constexpr int32 MaxStemChars = 6;
    // Characters of each observation read for the ranking (tool results start with their most useful lines).
    inline constexpr int32 MaxStepChars = 2000;
    // Weight of the terms that come only from a step (the goal's terms weigh 1).
    inline constexpr double StepWeight = 0.5;

    /** Term frequencies of each document and the statistics BM25 needs. */
    struct FBm25Index
    {
        TArray<TMap<FString, int32>> Frequencies;
        TArray<int32> Lengths;
        // Number of documents that contain each term.
        TMap<FString, int32> DocumentCounts;
        double AverageLength = 0.0;
    };

    UEASSISTEDITOR_API TArray<FString> Tokenize(const FString& Text);
    // Stem of one lowercase, accent-free word.
    UEASSISTEDITOR_API FString Stem(const FString& Word);
    UEASSISTEDITOR_API FString DocumentText(const FUEAssistAgentToolSpec& Tool);
    UEASSISTEDITOR_API FBm25Index BuildIndex(const TArray<FString>& Documents);
    // Query terms and weights: StepText's terms StepWeight, Goal's terms 1, plus the glossary's English terms.
    UEASSISTEDITOR_API TMap<FString, double> BuildQuery(const FString& Goal, const FString& StepText);
    // One BM25 score per document, in document order.
    UEASSISTEDITOR_API TArray<double> Score(const FBm25Index& Index, const TMap<FString, double>& Query);

    // How many tools the model sees: all of them online, for large models (>= 20B), from reliability 0.75, or for a
    // catalog of at most MinTools; otherwise clamp(ceil(N * odds(p) / odds(0.75)), MinTools, N), p = ToolReliability().
    UEASSISTEDITOR_API int32 ToolBudget(int32 NumTools, bool bOnline, const FUEAssistModelProfile& Profile);
    // The selected tools in catalog order (see the namespace comment). Deterministic: ties keep the catalog order.
    UEASSISTEDITOR_API TArray<FUEAssistAgentToolSpec> Select(const TArray<FUEAssistAgentToolSpec>& All, const FString& Goal, const TArray<FUEAssistAgentStep>& Steps, int32 Budget);
}
