#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Tools/UEAssistToolRegistry.h"
#include "Tools/UEAssistVerify.h"

/** A tool the agent may call. Read tools run at once; write tools follow the project rules (confirmation, transaction). */
struct FUEAssistAgentToolSpec
{
    FString Name;
    FString Description;
    TArray<FUEAssistToolParam> Params;
    bool bWrites = false;
};

/** One step of the agent: what it thought, the tool it called with its arguments, and what came back. */
struct FUEAssistAgentStep
{
    FString Thought;
    FString Tool;
    TSharedPtr<FJsonObject> Args;
    FString Observation;
    bool bError = false;
    // Same call as an earlier step: not run again.
    bool bRepeat = false;
    // Read-back of a successful write (None for reads, failures, refusals and repeats): the explicit input of the
    // reliability statistics and of agent policies (FUEAssistAgentContext::Steps).
    EUEAssistVerdict Verdict = EUEAssistVerdict::None;
};

/**
 * Agent loop logic, independent of Unreal and of the model provider (unit-tested):
 *  - each answer is one JSON step {"thought", "action": {"tool", "args"}} constrained by a schema with one variant per
 *    tool (closed argument objects), so even a small local model cannot call an unknown tool or invent arguments;
 *  - the transcript of earlier steps fits a character budget: thoughts and calls are kept whole, observations share
 *    the rest by water-filling with weights lambda^(age), so recent results keep more detail and short results give
 *    their unused share to the others;
 *  - a call whose normalized arguments match an earlier one (Jaccard similarity of their tokens >= threshold) is a
 *    repeat: it is not run again, and repeats or errors in a row end the loop with a final answer.
 */
namespace UEAssist::Agent
{
    inline const TCHAR* FinalTool = TEXT("final_answer");

    UEASSISTEDITOR_API FUEAssistAgentToolSpec FinalAnswerSpec();
    // bFinalOnly: the last allowed step must answer.
    UEASSISTEDITOR_API TSharedRef<FJsonObject> BuildStepSchema(const TArray<FUEAssistAgentToolSpec>& Tools, bool bFinalOnly);
    UEASSISTEDITOR_API FString BuildInstructions(const TArray<FUEAssistAgentToolSpec>& Tools, int32 MaxSteps);
    UEASSISTEDITOR_API bool ParseStep(const FString& Text, FUEAssistAgentStep& Out, FString& OutError);

    // Head and tail of a text that does not fit (the middle is replaced by a marker).
    UEASSISTEDITOR_API FString Fit(const FString& Text, int32 MaxChars);
    // Characters given to each observation (oldest first), see the namespace comment.
    UEASSISTEDITOR_API TArray<int32> AllocateBudget(const TArray<int32>& Lengths, int32 Budget, double Decay);
    UEASSISTEDITOR_API FString BuildTranscript(const TArray<FUEAssistAgentStep>& Steps, int32 BudgetChars, double Decay = 0.7);

    // Tool name and arguments with sorted keys: equal calls give equal keys.
    UEASSISTEDITOR_API FString CallKey(const FString& Tool, const TSharedPtr<FJsonObject>& Args);
    UEASSISTEDITOR_API double Similarity(const FString& A, const FString& B);
    // Index of the earlier step this call repeats, INDEX_NONE otherwise.
    UEASSISTEDITOR_API int32 FindRepeat(const TArray<FUEAssistAgentStep>& Steps, const FString& Tool, const TSharedPtr<FJsonObject>& Args, double Threshold = 0.9);
    UEASSISTEDITOR_API FString DescribeCall(const FString& Tool, const TSharedPtr<FJsonObject>& Args, int32 MaxChars = 300);
}
