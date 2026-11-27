#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "UEAssistTypes.h"

enum class EUEAssistTaskStatus : uint8
{
    Queued,
    Running,
    AwaitingApproval,
    AwaitingBuild,
    Done,
    Failed,
    Cancelled,
    NeedsUserDecision,
    Interrupted
};

/** One task of the persistent queue (Saved/UE_ASSIST/task_state.json), kept across editor restarts. */
struct UEASSISTEDITOR_API FUEAssistTaskRecord
{
    FString Id;
    FString Prompt;
    EUEAssistEngine Engine = EUEAssistEngine::Local;
    EUEAssistWorkType WorkType = EUEAssistWorkType::TextCode;
    EUEAssistRoute Route = EUEAssistRoute::Auto;
    bool bPlanOnly = false;
    // Chat conversation this task belongs to (empty: standalone task).
    FString ConversationId;
    // Files joined as references (paths, read again when the task runs).
    TArray<FString> Attachments;
    // Full answer of a text task, sent back to the model in the next turns of the conversation.
    FString Answer;
    EUEAssistTaskStatus Status = EUEAssistTaskStatus::Queued;
    FString ProviderId;
    // Number of times the proposal was executed (script run, files compiled, plan applied).
    int32 Attempts = 0;
    // Queued again so the model fixes the last failure (LastError holds the error or compiler diagnostics).
    bool bCorrectionPending = false;
    FString LastError;
    FString ResultSummary;
    TArray<FString> TouchedFiles;
    TSharedPtr<FJsonObject> Proposal;
    int64 Tokens = 0;
    double CostUsd = 0.0;
    FDateTime Created;
    FDateTime Updated;

    bool IsFinished() const;
    TSharedRef<FJsonObject> ToJson() const;
    static bool FromJson(const TSharedPtr<FJsonObject>& Json, FUEAssistTaskRecord& Out);
};

class UEASSISTEDITOR_API FUEAssistTaskStore
{
public:
    static FString GetPath();
    static const TCHAR* StatusLabel(EUEAssistTaskStatus Status);
    static const TCHAR* StatusKey(EUEAssistTaskStatus Status);

    // Tasks that were running when the editor stopped become Interrupted; builds in progress stay AwaitingBuild.
    void Load();
    void Save() const;
    void SetPathForTests(const FString& InPath) { PathOverride = InPath; }
    // Test stores use their own ids so their backups and build logs never mix with the project's tasks.
    void SetIdPrefix(const FString& InPrefix) { IdPrefix = InPrefix; }

    FUEAssistTaskRecord& Create(const FString& Prompt, EUEAssistEngine Engine, EUEAssistWorkType WorkType, EUEAssistRoute Route, bool bPlanOnly);
    FUEAssistTaskRecord* Find(const FString& Id);
    FUEAssistTaskRecord* NextQueued();
    void SetStatus(const FString& Id, EUEAssistTaskStatus Status, const FString& Detail = FString());
    const TArray<FUEAssistTaskRecord>& GetAll() const { return Tasks; }
    TArray<FString> FindIdsWithStatus(EUEAssistTaskStatus Status) const;

private:
    FString ActivePath() const { return PathOverride.IsEmpty() ? GetPath() : PathOverride; }

    TArray<FUEAssistTaskRecord> Tasks;
    int32 NextNumber = 1;
    FString PathOverride;
    FString IdPrefix = TEXT("UEA-");
};
