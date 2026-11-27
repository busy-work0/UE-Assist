#include "Runtime/UEAssistCapabilityStats.h"

#include "Core/UEAssistJson.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

FUEAssistCapabilityStats& FUEAssistCapabilityStats::Get()
{
    static FUEAssistCapabilityStats Stats;
    return Stats;
}

FString FUEAssistCapabilityStats::GetPath()
{
    return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("UE_ASSIST"), TEXT("capabilities.json"));
}

FString FUEAssistCapabilityStats::Key(const FString& ProviderId, EUEAssistWorkType WorkType)
{
    return ProviderId + TEXT("|") + LexToString(WorkType);
}

void FUEAssistCapabilityStats::Load()
{
    Entries.Reset();
    FString Text;
    if (!FFileHelper::LoadFileToString(Text, *GetPath()))
    {
        return;
    }
    const TSharedPtr<FJsonObject> Root = UEAssist::Json::Parse(Text);
    if (!Root.IsValid())
    {
        return;
    }
    for (const TPair<FString, TSharedPtr<FJsonValue>>& Field : Root->Values)
    {
        if (Field.Value.IsValid() && Field.Value->Type == EJson::Object)
        {
            const TSharedPtr<FJsonObject> Object = Field.Value->AsObject();
            FUEAssistCapabilityEntry Entry;
            Object->TryGetNumberField(TEXT("runs"), Entry.Runs);
            Object->TryGetNumberField(TEXT("first_try"), Entry.FirstTry);
            Object->TryGetNumberField(TEXT("succeeded"), Entry.Succeeded);
            Entries.Add(Field.Key, Entry);
        }
    }
}

void FUEAssistCapabilityStats::Save() const
{
    TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
    for (const TPair<FString, FUEAssistCapabilityEntry>& Pair : Entries)
    {
        TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();
        Object->SetNumberField(TEXT("runs"), Pair.Value.Runs);
        Object->SetNumberField(TEXT("first_try"), Pair.Value.FirstTry);
        Object->SetNumberField(TEXT("succeeded"), Pair.Value.Succeeded);
        Object->SetNumberField(TEXT("score"), Pair.Value.Score());
        Root->SetObjectField(Pair.Key, Object);
    }
    FFileHelper::SaveStringToFile(UEAssist::Json::Serialize(Root), *GetPath(), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
}

void FUEAssistCapabilityStats::Record(const FString& ProviderId, EUEAssistWorkType WorkType, bool bSucceeded, bool bFirstTry)
{
    if (ProviderId.IsEmpty())
    {
        return;
    }
    FUEAssistCapabilityEntry& Entry = Entries.FindOrAdd(Key(ProviderId, WorkType));
    ++Entry.Runs;
    Entry.Succeeded += bSucceeded ? 1 : 0;
    Entry.FirstTry += (bSucceeded && bFirstTry) ? 1 : 0;
    Save();
}

FUEAssistCapabilityEntry FUEAssistCapabilityStats::GetEntry(const FString& ProviderId, EUEAssistWorkType WorkType) const
{
    const FUEAssistCapabilityEntry* Found = Entries.Find(Key(ProviderId, WorkType));
    return Found ? *Found : FUEAssistCapabilityEntry();
}

EUEAssistEngine FUEAssistCapabilityStats::ChooseEngine(const FUEAssistCapabilityEntry& Local, const FUEAssistCapabilityEntry& Online)
{
    if (Local.Runs < 3)
    {
        return EUEAssistEngine::Local;
    }
    return Online.Score() - Local.Score() > 0.15 ? EUEAssistEngine::Online : EUEAssistEngine::Local;
}

FString FUEAssistCapabilityStats::Describe() const
{
    if (Entries.IsEmpty())
    {
        return TEXT("Aucune mesure pour l'instant.");
    }
    TArray<FString> Lines;
    for (const TPair<FString, FUEAssistCapabilityEntry>& Pair : Entries)
    {
        Lines.Add(FString::Printf(TEXT("%s : %d/%d réussies (%d du premier coup), score %.2f"),
            *Pair.Key.Replace(TEXT("|"), TEXT(" / ")), Pair.Value.Succeeded, Pair.Value.Runs, Pair.Value.FirstTry, Pair.Value.Score()));
    }
    Lines.Sort();
    return FString::Join(Lines, TEXT("\n"));
}
