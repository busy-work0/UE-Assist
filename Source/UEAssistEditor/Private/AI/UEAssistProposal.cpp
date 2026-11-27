#include "AI/UEAssistProposal.h"

const TCHAR* FUEAssistProposal::KindName(EUEAssistProposalKind Kind)
{
    switch (Kind)
    {
    case EUEAssistProposalKind::ActionPlan: return TEXT("plan");
    case EUEAssistProposalKind::PythonScript: return TEXT("python");
    case EUEAssistProposalKind::CodeChange: return TEXT("code");
    default: return TEXT("none");
    }
}

TSharedRef<FJsonObject> FUEAssistProposal::ToJson() const
{
    TSharedRef<FJsonObject> Json = MakeShared<FJsonObject>();
    Json->SetStringField(TEXT("kind"), KindName(Kind));
    Json->SetStringField(TEXT("summary"), Summary);
    Json->SetStringField(TEXT("warnings"), Warnings);
    Json->SetStringField(TEXT("review_notes"), ReviewNotes);
    Json->SetBoolField(TEXT("review_approved"), bReviewApproved);
    Json->SetNumberField(TEXT("attempt"), Attempt);
    if (Plan.IsValid())
    {
        TArray<TSharedPtr<FJsonValue>> Actions;
        for (const FUEAssistAction& Action : Plan->Actions)
        {
            TSharedRef<FJsonObject> Item = MakeShared<FJsonObject>();
            Item->SetStringField(TEXT("tool"), Action.Tool);
            Item->SetObjectField(TEXT("args"), Action.Args.IsValid() ? Action.Args : MakeShared<FJsonObject>());
            Actions.Add(MakeShared<FJsonValueObject>(Item));
        }
        TSharedRef<FJsonObject> PlanJson = MakeShared<FJsonObject>();
        PlanJson->SetStringField(TEXT("summary"), Plan->Summary);
        PlanJson->SetArrayField(TEXT("actions"), Actions);
        Json->SetObjectField(TEXT("plan"), PlanJson);
    }
    if (!Script.IsEmpty())
    {
        Json->SetStringField(TEXT("script"), Script);
    }
    if (!Diff.IsEmpty())
    {
        Json->SetStringField(TEXT("diff"), Diff);
    }
    TArray<TSharedPtr<FJsonValue>> FileValues;
    for (const FUEAssistFileChange& File : Files)
    {
        TSharedRef<FJsonObject> Item = MakeShared<FJsonObject>();
        Item->SetStringField(TEXT("path"), File.Path);
        Item->SetStringField(TEXT("content"), File.NewContent);
        Item->SetBoolField(TEXT("existed"), File.bExisted);
        FileValues.Add(MakeShared<FJsonValueObject>(Item));
    }
    Json->SetArrayField(TEXT("files"), FileValues);
    return Json;
}

bool FUEAssistProposal::FromJson(const TSharedPtr<FJsonObject>& Json, FUEAssistProposal& Out)
{
    Out = FUEAssistProposal();
    if (!Json.IsValid())
    {
        return false;
    }
    const FString Kind = Json->GetStringField(TEXT("kind"));
    Out.Kind = Kind == TEXT("plan") ? EUEAssistProposalKind::ActionPlan
        : Kind == TEXT("python") ? EUEAssistProposalKind::PythonScript
        : Kind == TEXT("code") ? EUEAssistProposalKind::CodeChange
        : EUEAssistProposalKind::None;
    Json->TryGetStringField(TEXT("summary"), Out.Summary);
    Json->TryGetStringField(TEXT("warnings"), Out.Warnings);
    Json->TryGetStringField(TEXT("review_notes"), Out.ReviewNotes);
    Json->TryGetBoolField(TEXT("review_approved"), Out.bReviewApproved);
    Json->TryGetNumberField(TEXT("attempt"), Out.Attempt);
    Json->TryGetStringField(TEXT("script"), Out.Script);
    Json->TryGetStringField(TEXT("diff"), Out.Diff);

    const TSharedPtr<FJsonObject>* PlanJson = nullptr;
    if (Json->TryGetObjectField(TEXT("plan"), PlanJson) && PlanJson)
    {
        Out.Plan = MakeShared<FUEAssistActionPlan>();
        (*PlanJson)->TryGetStringField(TEXT("summary"), Out.Plan->Summary);
        const TArray<TSharedPtr<FJsonValue>>* Actions = nullptr;
        if ((*PlanJson)->TryGetArrayField(TEXT("actions"), Actions) && Actions)
        {
            for (const TSharedPtr<FJsonValue>& Value : *Actions)
            {
                if (!Value.IsValid() || Value->Type != EJson::Object)
                {
                    continue;
                }
                FUEAssistAction Action;
                Value->AsObject()->TryGetStringField(TEXT("tool"), Action.Tool);
                const TSharedPtr<FJsonObject>* Args = nullptr;
                Action.Args = (Value->AsObject()->TryGetObjectField(TEXT("args"), Args) && Args) ? *Args : MakeShared<FJsonObject>();
                Out.Plan->Actions.Add(Action);
            }
        }
    }

    const TArray<TSharedPtr<FJsonValue>>* FileValues = nullptr;
    if (Json->TryGetArrayField(TEXT("files"), FileValues) && FileValues)
    {
        for (const TSharedPtr<FJsonValue>& Value : *FileValues)
        {
            if (!Value.IsValid() || Value->Type != EJson::Object)
            {
                continue;
            }
            FUEAssistFileChange File;
            Value->AsObject()->TryGetStringField(TEXT("path"), File.Path);
            Value->AsObject()->TryGetStringField(TEXT("content"), File.NewContent);
            Value->AsObject()->TryGetBoolField(TEXT("existed"), File.bExisted);
            Out.Files.Add(File);
        }
    }
    return Out.Kind != EUEAssistProposalKind::None;
}

FString FUEAssistProposal::Describe(const FUEAssistToolRegistry* Tools) const
{
    FString Text;
    if (Attempt > 1)
    {
        Text += FString::Printf(TEXT("Tentative %d.\n"), Attempt);
    }
    switch (Kind)
    {
    case EUEAssistProposalKind::ActionPlan:
        Text += (Plan.IsValid() && Tools) ? Tools->DescribePlan(*Plan) : Summary;
        break;
    case EUEAssistProposalKind::PythonScript:
        Text += Summary + TEXT("\n\n```python\n") + Script + TEXT("\n```");
        break;
    case EUEAssistProposalKind::CodeChange:
        Text += Summary + TEXT("\n\n") + Diff;
        break;
    default:
        break;
    }
    if (!Warnings.IsEmpty())
    {
        Text += TEXT("\n[ATTENTION] ") + Warnings;
    }
    if (!ReviewNotes.IsEmpty())
    {
        Text += FString::Printf(TEXT("\n[REVUE %s] %s"), bReviewApproved ? TEXT("favorable") : TEXT("réservée"), *ReviewNotes);
    }
    return Text;
}
