#include "Runtime/UEAssistTaskStore.h"

#include "Core/UEAssistJson.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace
{
    constexpr int32 MaxStoredTasks = 200;

    template<typename TEnum>
    TEnum EnumFromIndex(int32 Value, TEnum Max)
    {
        return static_cast<TEnum>(FMath::Clamp(Value, 0, static_cast<int32>(Max)));
    }
}

bool FUEAssistTaskRecord::IsFinished() const
{
    return Status == EUEAssistTaskStatus::Done || Status == EUEAssistTaskStatus::Failed
        || Status == EUEAssistTaskStatus::Cancelled || Status == EUEAssistTaskStatus::NeedsUserDecision
        || Status == EUEAssistTaskStatus::Interrupted;
}

TSharedRef<FJsonObject> FUEAssistTaskRecord::ToJson() const
{
    TSharedRef<FJsonObject> Json = MakeShared<FJsonObject>();
    Json->SetStringField(TEXT("task_id"), Id);
    Json->SetStringField(TEXT("goal"), Prompt);
    Json->SetNumberField(TEXT("engine"), static_cast<int32>(Engine));
    Json->SetNumberField(TEXT("work_type"), static_cast<int32>(WorkType));
    Json->SetNumberField(TEXT("route"), static_cast<int32>(Route));
    Json->SetBoolField(TEXT("plan_only"), bPlanOnly);
    if (!ConversationId.IsEmpty())
    {
        Json->SetStringField(TEXT("conversation"), ConversationId);
    }
    if (Attachments.Num() > 0)
    {
        TArray<TSharedPtr<FJsonValue>> Joined;
        for (const FString& Path : Attachments)
        {
            Joined.Add(MakeShared<FJsonValueString>(Path));
        }
        Json->SetArrayField(TEXT("attachments"), Joined);
    }
    if (!Answer.IsEmpty())
    {
        Json->SetStringField(TEXT("answer"), Answer);
    }
    Json->SetStringField(TEXT("status"), FUEAssistTaskStore::StatusKey(Status));
    Json->SetStringField(TEXT("provider"), ProviderId);
    Json->SetNumberField(TEXT("attempts"), Attempts);
    Json->SetBoolField(TEXT("correction_pending"), bCorrectionPending);
    Json->SetStringField(TEXT("last_error"), LastError);
    Json->SetStringField(TEXT("result"), ResultSummary);
    TArray<TSharedPtr<FJsonValue>> Files;
    for (const FString& File : TouchedFiles)
    {
        Files.Add(MakeShared<FJsonValueString>(File));
    }
    Json->SetArrayField(TEXT("files_touched"), Files);
    if (Proposal.IsValid())
    {
        Json->SetObjectField(TEXT("proposal"), Proposal);
    }
    Json->SetNumberField(TEXT("tokens"), static_cast<double>(Tokens));
    Json->SetNumberField(TEXT("cost_usd"), CostUsd);
    Json->SetStringField(TEXT("created_utc"), Created.ToIso8601());
    Json->SetStringField(TEXT("updated_utc"), Updated.ToIso8601());
    return Json;
}

bool FUEAssistTaskRecord::FromJson(const TSharedPtr<FJsonObject>& Json, FUEAssistTaskRecord& Out)
{
    if (!Json.IsValid() || !Json->TryGetStringField(TEXT("task_id"), Out.Id))
    {
        return false;
    }
    Json->TryGetStringField(TEXT("goal"), Out.Prompt);
    int32 Number = 0;
    Json->TryGetNumberField(TEXT("engine"), Number);
    Out.Engine = EnumFromIndex(Number, EUEAssistEngine::Auto);
    Number = 0;
    Json->TryGetNumberField(TEXT("work_type"), Number);
    Out.WorkType = EnumFromIndex(Number, EUEAssistWorkType::Model3D);
    Number = 0;
    Json->TryGetNumberField(TEXT("route"), Number);
    Out.Route = EnumFromIndex(Number, EUEAssistRoute::LocalTeam);
    Json->TryGetBoolField(TEXT("plan_only"), Out.bPlanOnly);
    Json->TryGetStringField(TEXT("conversation"), Out.ConversationId);
    const TArray<TSharedPtr<FJsonValue>>* Joined = nullptr;
    if (Json->TryGetArrayField(TEXT("attachments"), Joined) && Joined)
    {
        for (const TSharedPtr<FJsonValue>& Path : *Joined)
        {
            Out.Attachments.Add(Path->AsString());
        }
    }
    Json->TryGetStringField(TEXT("answer"), Out.Answer);

    FString StatusText;
    Json->TryGetStringField(TEXT("status"), StatusText);
    Out.Status = EUEAssistTaskStatus::Interrupted;
    for (int32 Index = 0; Index <= static_cast<int32>(EUEAssistTaskStatus::Interrupted); ++Index)
    {
        if (StatusText == FUEAssistTaskStore::StatusKey(static_cast<EUEAssistTaskStatus>(Index)))
        {
            Out.Status = static_cast<EUEAssistTaskStatus>(Index);
        }
    }

    Json->TryGetStringField(TEXT("provider"), Out.ProviderId);
    Json->TryGetNumberField(TEXT("attempts"), Out.Attempts);
    Json->TryGetBoolField(TEXT("correction_pending"), Out.bCorrectionPending);
    Json->TryGetStringField(TEXT("last_error"), Out.LastError);
    Json->TryGetStringField(TEXT("result"), Out.ResultSummary);
    const TArray<TSharedPtr<FJsonValue>>* Files = nullptr;
    if (Json->TryGetArrayField(TEXT("files_touched"), Files) && Files)
    {
        for (const TSharedPtr<FJsonValue>& File : *Files)
        {
            Out.TouchedFiles.Add(File->AsString());
        }
    }
    const TSharedPtr<FJsonObject>* Proposal = nullptr;
    if (Json->TryGetObjectField(TEXT("proposal"), Proposal) && Proposal)
    {
        Out.Proposal = *Proposal;
    }
    double Tokens = 0.0;
    Json->TryGetNumberField(TEXT("tokens"), Tokens);
    Out.Tokens = static_cast<int64>(Tokens);
    Json->TryGetNumberField(TEXT("cost_usd"), Out.CostUsd);
    FDateTime::ParseIso8601(*Json->GetStringField(TEXT("created_utc")), Out.Created);
    FDateTime::ParseIso8601(*Json->GetStringField(TEXT("updated_utc")), Out.Updated);
    return true;
}

FString FUEAssistTaskStore::GetPath()
{
    return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("UE_ASSIST"), TEXT("task_state.json"));
}

const TCHAR* FUEAssistTaskStore::StatusKey(EUEAssistTaskStatus Status)
{
    switch (Status)
    {
    case EUEAssistTaskStatus::Queued: return TEXT("queued");
    case EUEAssistTaskStatus::Running: return TEXT("running");
    case EUEAssistTaskStatus::AwaitingApproval: return TEXT("awaiting_approval");
    case EUEAssistTaskStatus::AwaitingBuild: return TEXT("awaiting_build");
    case EUEAssistTaskStatus::Done: return TEXT("done");
    case EUEAssistTaskStatus::Failed: return TEXT("failed");
    case EUEAssistTaskStatus::Cancelled: return TEXT("cancelled");
    case EUEAssistTaskStatus::NeedsUserDecision: return TEXT("needs_user_decision");
    default: return TEXT("interrupted");
    }
}

const TCHAR* FUEAssistTaskStore::StatusLabel(EUEAssistTaskStatus Status)
{
    switch (Status)
    {
    case EUEAssistTaskStatus::Queued: return TEXT("en file");
    case EUEAssistTaskStatus::Running: return TEXT("en cours");
    case EUEAssistTaskStatus::AwaitingApproval: return TEXT("à valider");
    case EUEAssistTaskStatus::AwaitingBuild: return TEXT("compilation hors éditeur");
    case EUEAssistTaskStatus::Done: return TEXT("terminée");
    case EUEAssistTaskStatus::Failed: return TEXT("échec");
    case EUEAssistTaskStatus::Cancelled: return TEXT("annulée");
    case EUEAssistTaskStatus::NeedsUserDecision: return TEXT("décision utilisateur requise");
    default: return TEXT("interrompue");
    }
}

void FUEAssistTaskStore::Load()
{
    Tasks.Reset();
    NextNumber = 1;
    FString Text;
    if (!FFileHelper::LoadFileToString(Text, *ActivePath()))
    {
        return;
    }
    const TSharedPtr<FJsonObject> Root = UEAssist::Json::Parse(Text);
    const TArray<TSharedPtr<FJsonValue>>* Items = nullptr;
    if (!Root.IsValid() || !Root->TryGetArrayField(TEXT("tasks"), Items) || !Items)
    {
        // Damaged file (crash during a save?): kept aside instead of being overwritten by the next save.
        IFileManager::Get().Move(*(ActivePath() + TEXT(".bad")), *ActivePath(), true, true, true, true);
        return;
    }
    Root->TryGetNumberField(TEXT("next_number"), NextNumber);
    for (const TSharedPtr<FJsonValue>& Item : *Items)
    {
        FUEAssistTaskRecord Record;
        if (Item.IsValid() && Item->Type == EJson::Object && FUEAssistTaskRecord::FromJson(Item->AsObject(), Record))
        {
            if (Record.Status == EUEAssistTaskStatus::Running)
            {
                Record.Status = EUEAssistTaskStatus::Interrupted;
                Record.LastError = TEXT("L'éditeur s'est arrêté pendant la tâche.");
            }
            Tasks.Add(Record);
        }
    }
}

void FUEAssistTaskStore::Save() const
{
    TArray<TSharedPtr<FJsonValue>> Items;
    for (const FUEAssistTaskRecord& Record : Tasks)
    {
        Items.Add(MakeShared<FJsonValueObject>(Record.ToJson()));
    }
    TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
    Root->SetNumberField(TEXT("schema_version"), 1);
    Root->SetNumberField(TEXT("next_number"), NextNumber);
    Root->SetArrayField(TEXT("tasks"), Items);
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(ActivePath()), true);
    // Written to a side file first: a crash mid-write cannot leave a truncated task_state.json behind.
    const FString Temp = ActivePath() + TEXT(".tmp");
    if (FFileHelper::SaveStringToFile(UEAssist::Json::Serialize(Root), *Temp, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
    {
        IFileManager::Get().Move(*ActivePath(), *Temp, true, true, true, true);
    }
}

FUEAssistTaskRecord& FUEAssistTaskStore::Create(const FString& Prompt, EUEAssistEngine Engine, EUEAssistWorkType WorkType, EUEAssistRoute Route, bool bPlanOnly)
{
    // Keep the history bounded: drop the oldest finished tasks; live tasks (queued, pending build...) are never dropped.
    while (Tasks.Num() >= MaxStoredTasks)
    {
        const int32 Finished = Tasks.IndexOfByPredicate([](const FUEAssistTaskRecord& Record) { return Record.IsFinished(); });
        if (Finished == INDEX_NONE)
        {
            break;
        }
        Tasks.RemoveAt(Finished);
    }
    FUEAssistTaskRecord Record;
    Record.Id = FString::Printf(TEXT("%s%04d"), *IdPrefix, NextNumber++);
    Record.Prompt = Prompt;
    Record.Engine = Engine;
    Record.WorkType = WorkType;
    Record.Route = Route;
    Record.bPlanOnly = bPlanOnly;
    Record.Created = FDateTime::UtcNow();
    Record.Updated = Record.Created;
    Tasks.Add(Record);
    Save();
    return Tasks.Last();
}

FUEAssistTaskRecord* FUEAssistTaskStore::Find(const FString& Id)
{
    return Tasks.FindByPredicate([&Id](const FUEAssistTaskRecord& Record) { return Record.Id == Id; });
}

FUEAssistTaskRecord* FUEAssistTaskStore::NextQueued()
{
    return Tasks.FindByPredicate([](const FUEAssistTaskRecord& Record) { return Record.Status == EUEAssistTaskStatus::Queued; });
}

void FUEAssistTaskStore::SetStatus(const FString& Id, EUEAssistTaskStatus Status, const FString& Detail)
{
    if (FUEAssistTaskRecord* Record = Find(Id))
    {
        Record->Status = Status;
        Record->Updated = FDateTime::UtcNow();
        if (!Detail.IsEmpty())
        {
            if (Status == EUEAssistTaskStatus::Failed || Status == EUEAssistTaskStatus::NeedsUserDecision || Status == EUEAssistTaskStatus::Cancelled
                || Status == EUEAssistTaskStatus::Interrupted)
            {
                Record->LastError = Detail;
            }
            else
            {
                Record->ResultSummary = Detail;
            }
        }
        Save();
    }
}

TArray<FString> FUEAssistTaskStore::FindIdsWithStatus(EUEAssistTaskStatus Status) const
{
    TArray<FString> Ids;
    for (const FUEAssistTaskRecord& Record : Tasks)
    {
        if (Record.Status == Status)
        {
            Ids.Add(Record.Id);
        }
    }
    return Ids;
}
