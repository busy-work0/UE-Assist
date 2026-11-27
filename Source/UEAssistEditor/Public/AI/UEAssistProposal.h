#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Tools/UEAssistToolRegistry.h"

struct FUEAssistFileChange
{
    // Relative to the project directory, forward slashes (e.g. "Source/Test/MyActor.cpp").
    FString Path;
    FString NewContent;
    FString OldContent;
    bool bExisted = false;
};

enum class EUEAssistProposalKind : uint8
{
    None,
    ActionPlan,
    PythonScript,
    CodeChange
};

/** Something the model proposes and the user applies: a tool plan, an editor script or a set of source files. */
struct UEASSISTEDITOR_API FUEAssistProposal
{
    EUEAssistProposalKind Kind = EUEAssistProposalKind::None;
    FString Summary;
    TSharedPtr<FUEAssistActionPlan> Plan;
    FString Script;
    TArray<FUEAssistFileChange> Files;
    FString Diff;
    FString Warnings;
    FString ReviewNotes;
    bool bReviewApproved = true;
    int32 Attempt = 1;

    TSharedRef<FJsonObject> ToJson() const;
    static bool FromJson(const TSharedPtr<FJsonObject>& Json, FUEAssistProposal& Out);
    FString Describe(const FUEAssistToolRegistry* Tools) const;
    static const TCHAR* KindName(EUEAssistProposalKind Kind);
};
