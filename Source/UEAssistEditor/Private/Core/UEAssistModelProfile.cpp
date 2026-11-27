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
}

FString FUEAssistModelProfile::SizeClass() const
{
    if (Billions <= 0.0)
    {
        return TEXT("unknown");
    }
    return Billions >= 20.0 ? TEXT("large") : (Billions >= 7.0 ? TEXT("medium") : TEXT("small"));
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
        Parts.Add(FString::Printf(TEXT("format %d/%d, outils %d/%d, %.1f tok/s, fiabilité agent %.0f %%"),
            FormatPasses, FormatTrials, ToolPasses, ToolTrials, TokensPerSecond, AgentReliability() * 100.0));
    }
    else
    {
        Parts.Add(TEXT("non étalonné"));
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
        FFileHelper::SaveStringToFile(UEAssist::Json::Serialize(Root.ToSharedRef()), *GetStorePath(), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
    }
}
