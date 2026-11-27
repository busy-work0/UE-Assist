#include "Core/UEAssistModelProfile.h"

#include "AI/UEAssistLlamaBuilds.h"
#include "Core/UEAssistGguf.h"
#include "Core/UEAssistJson.h"
#include "Core/UEAssistTuning.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace
{
    FString& StoreOverride()
    {
        static FString Path;
        return Path;
    }

    FString Key(const FString& Path)
    {
        return FPaths::ConvertRelativePathToFull(Path).ToLower();
    }

    TSharedPtr<FJsonObject> LoadStore()
    {
        FString Text;
        return FFileHelper::LoadFileToString(Text, *UEAssist::ModelProfiles::GetStorePath()) ? UEAssist::Json::Parse(Text) : nullptr;
    }

    TSharedRef<FJsonObject> EvidenceToJson(const FUEAssistEvidence& Evidence)
    {
        TSharedRef<FJsonObject> Json = MakeShared<FJsonObject>();
        Json->SetNumberField(TEXT("passes"), Evidence.Passes);
        Json->SetNumberField(TEXT("trials"), Evidence.Trials);
        Json->SetNumberField(TEXT("count"), Evidence.Count);
        return Json;
    }

    // Absent in 0.8 profiles: no evidence, the reliability is the calibration's. Damaged values are brought back to
    // what the update rule allows (0 <= passes <= trials <= 1 / (1 - gamma)), keeping their ratio.
    void EvidenceFromJson(const TSharedPtr<FJsonObject>& Json, const TCHAR* Field, FUEAssistEvidence& Out)
    {
        const TSharedPtr<FJsonObject>* Object = nullptr;
        if (!Json->TryGetObjectField(Field, Object) || !Object || !Object->IsValid())
        {
            return;
        }
        double Passes = 0.0;
        double Trials = 0.0;
        int32 Count = 0;
        (*Object)->TryGetNumberField(TEXT("passes"), Passes);
        (*Object)->TryGetNumberField(TEXT("trials"), Trials);
        (*Object)->TryGetNumberField(TEXT("count"), Count);
        const double MaxTrials = 1.0 / (1.0 - UEAssist::Reliability::Forgetting);
        const double Scale = Trials > MaxTrials ? MaxTrials / Trials : 1.0;
        Out.Trials = FMath::Clamp(Trials * Scale, 0.0, MaxTrials);
        Out.Passes = FMath::Clamp(Passes * Scale, 0.0, Out.Trials);
        Out.Count = FMath::Max(Count, 0);
    }
}

FString FUEAssistModelProfile::SizeClass() const
{
    if (Billions <= 0.0)
    {
        return TEXT("unknown");
    }
    return Billions >= 20.0 ? TEXT("large") : (Billions >= 7.0 ? TEXT("medium") : TEXT("small"));
}

double FUEAssistModelProfile::AgentReliabilityLowerBound() const
{
    using UEAssist::Reliability::LowerBound;
    return LowerBound(FormatPasses + RunFormat.Passes, FormatTrials + RunFormat.Trials) * LowerBound(ToolPasses + RunTool.Passes, ToolTrials + RunTool.Trials);
}

FString FUEAssistModelProfile::Describe() const
{
    TArray<FString> Parts;
    if (Billions > 0.0)
    {
        Parts.Add(FString::Printf(TEXT("%.1fB"), Billions));
    }
    if (bMoE) { Parts.Add(TEXT("MoE")); }
    if (bVision) { Parts.Add(TEXT("vision")); }
    if (bThinking) { Parts.Add(TEXT("raisonnement")); }
    if (ContextLength > 0)
    {
        Parts.Add(FString::Printf(TEXT("contexte max %d"), ContextLength));
    }
    if (bCalibrated)
    {
        Parts.Add(FString::Printf(TEXT("format %d/%d, outils %d/%d, %.1f tok/s"), FormatPasses, FormatTrials, ToolPasses, ToolTrials, TokensPerSecond));
    }
    else
    {
        Parts.Add(TEXT("non étalonné"));
    }
    if (RunFormat.Count > 0)
    {
        Parts.Add(FString::Printf(TEXT("%d étape(s) réelle(s)"), RunFormat.Count));
    }
    if (bCalibrated || RunFormat.Count > 0)
    {
        Parts.Add(FString::Printf(TEXT("fiabilité agent %.0f %%"), AgentReliability() * 100.0));
    }
    return FString::Join(Parts, TEXT(", "));
}

TSharedRef<FJsonObject> FUEAssistModelProfile::ToJson() const
{
    TSharedRef<FJsonObject> Json = MakeShared<FJsonObject>();
    Json->SetStringField(TEXT("path"), Path);
    Json->SetNumberField(TEXT("file_size"), static_cast<double>(FileSize));
    Json->SetStringField(TEXT("architecture"), Architecture);
    Json->SetNumberField(TEXT("billions"), Billions);
    Json->SetNumberField(TEXT("context_length"), ContextLength);
    Json->SetBoolField(TEXT("vision"), bVision);
    Json->SetBoolField(TEXT("moe"), bMoE);
    Json->SetBoolField(TEXT("thinking"), bThinking);
    Json->SetBoolField(TEXT("calibrated"), bCalibrated);
    Json->SetNumberField(TEXT("format_trials"), FormatTrials);
    Json->SetNumberField(TEXT("format_passes"), FormatPasses);
    Json->SetNumberField(TEXT("tool_trials"), ToolTrials);
    Json->SetNumberField(TEXT("tool_passes"), ToolPasses);
    Json->SetNumberField(TEXT("tokens_per_second"), TokensPerSecond);
    Json->SetStringField(TEXT("calibrated_utc"), CalibratedAt.ToIso8601());
    Json->SetObjectField(TEXT("run_format"), EvidenceToJson(RunFormat));
    Json->SetObjectField(TEXT("run_tool"), EvidenceToJson(RunTool));
    return Json;
}

bool FUEAssistModelProfile::FromJson(const TSharedPtr<FJsonObject>& Json, FUEAssistModelProfile& Out)
{
    if (!Json.IsValid() || !Json->TryGetStringField(TEXT("path"), Out.Path))
    {
        return false;
    }
    double Size = 0.0;
    Json->TryGetNumberField(TEXT("file_size"), Size);
    Out.FileSize = static_cast<int64>(Size);
    Json->TryGetStringField(TEXT("architecture"), Out.Architecture);
    Json->TryGetNumberField(TEXT("billions"), Out.Billions);
    Json->TryGetNumberField(TEXT("context_length"), Out.ContextLength);
    Json->TryGetBoolField(TEXT("vision"), Out.bVision);
    Json->TryGetBoolField(TEXT("moe"), Out.bMoE);
    Json->TryGetBoolField(TEXT("thinking"), Out.bThinking);
    Json->TryGetBoolField(TEXT("calibrated"), Out.bCalibrated);
    Json->TryGetNumberField(TEXT("format_trials"), Out.FormatTrials);
    Json->TryGetNumberField(TEXT("format_passes"), Out.FormatPasses);
    Json->TryGetNumberField(TEXT("tool_trials"), Out.ToolTrials);
    Json->TryGetNumberField(TEXT("tool_passes"), Out.ToolPasses);
    Json->TryGetNumberField(TEXT("tokens_per_second"), Out.TokensPerSecond);
    FString Date;
    if (Json->TryGetStringField(TEXT("calibrated_utc"), Date))
    {
        FDateTime::ParseIso8601(*Date, Out.CalibratedAt);
    }
    EvidenceFromJson(Json, TEXT("run_format"), Out.RunFormat);
    EvidenceFromJson(Json, TEXT("run_tool"), Out.RunTool);
    return true;
}

namespace UEAssist::ModelProfiles
{
    FString GetStorePath()
    {
        return StoreOverride().IsEmpty() ? FPaths::Combine(FPlatformProcess::UserSettingsDir(), TEXT("UEAssist"), TEXT("model_profiles.json")) : StoreOverride();
    }

    void SetStorePathForTests(const FString& Path)
    {
        StoreOverride() = Path;
    }

    FUEAssistModelProfile BuildStatic(const FString& ModelPath)
    {
        FUEAssistModelProfile Profile;
        Profile.Path = FPaths::ConvertRelativePathToFull(ModelPath);
        Profile.FileSize = IFileManager::Get().FileSize(*ModelPath);
        const FUEAssistGgufInfo Info = UEAssist::Gguf::ReadInfo(ModelPath);
        Profile.Architecture = Info.Architecture;
        Profile.ContextLength = Info.ContextLength;
        Profile.bMoE = Info.ExpertCount > 0;
        Profile.bThinking = Info.bThinking;
        // Size label first ("9B"), then the model name and the file name.
        for (const FString& Source : { Info.SizeLabel, Info.Name, FPaths::GetBaseFilename(ModelPath) })
        {
            Profile.Billions = UEAssist::Tuning::ParseBillions(Source);
            if (Profile.Billions > 0.0)
            {
                break;
            }
        }
        Profile.bVision = !UEAssist::LlamaBuilds::FindProjector(ModelPath, FString()).IsEmpty();
        return Profile;
    }

    FUEAssistModelProfile Get(const FString& ModelPath)
    {
        const TSharedPtr<FJsonObject> Root = LoadStore();
        const TSharedPtr<FJsonObject>* Stored = nullptr;
        FUEAssistModelProfile Profile;
        if (Root.IsValid() && Root->TryGetObjectField(Key(ModelPath), Stored) && Stored && FUEAssistModelProfile::FromJson(*Stored, Profile)
            && Profile.FileSize == IFileManager::Get().FileSize(*ModelPath))
        {
            // The projector may have been added or removed since the calibration.
            Profile.bVision = !UEAssist::LlamaBuilds::FindProjector(ModelPath, FString()).IsEmpty();
            return Profile;
        }
        return BuildStatic(ModelPath);
    }

    void Store(const FUEAssistModelProfile& Profile)
    {
        TSharedPtr<FJsonObject> Root = LoadStore();
        if (!Root.IsValid())
        {
            Root = MakeShared<FJsonObject>();
        }
        Root->SetObjectField(Key(Profile.Path), Profile.ToJson());
        // Written after every local agent task: atomically, so a crash mid-write cannot truncate the store.
        UEAssist::Json::SaveFile(GetStorePath(), Root.ToSharedRef());
    }

    void Learn(FUEAssistModelProfile& Profile, const FUEAssistEvidence& Format, const FUEAssistEvidence& Tool)
    {
        UEAssist::Reliability::Merge(Profile.RunFormat, Format);
        UEAssist::Reliability::Merge(Profile.RunTool, Tool);
    }

    bool RecordRun(const FUEAssistModelProfile& Snapshot, const FUEAssistEvidence& Format, const FUEAssistEvidence& Tool, FUEAssistModelProfile* OutProfile)
    {
        if (Snapshot.Path.IsEmpty() || Snapshot.FileSize <= 0 || Format.Count + Tool.Count == 0)
        {
            return false;
        }
        // The stored profile is read again: it is the reference, the snapshot only identifies the file.
        FUEAssistModelProfile Profile = Get(Snapshot.Path);
        if (Profile.FileSize != Snapshot.FileSize)
        {
            // Replaced during the task: these steps were made by the old file.
            return false;
        }
        Learn(Profile, Format, Tool);
        Store(Profile);
        if (OutProfile)
        {
            *OutProfile = Profile;
        }
        return true;
    }
}
