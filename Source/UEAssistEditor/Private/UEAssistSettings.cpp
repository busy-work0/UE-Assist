#include "UEAssistSettings.h"

#include "Misc/PackageName.h"
#include "Misc/Paths.h"

UUEAssistSettings::UUEAssistSettings()
{
    AnthropicModel = TEXT("claude-opus-5-5");
    AnthropicBaseUrl = TEXT("https://api.anthropic.com");
    AnthropicApiKeyName = TEXT("ANTHROPIC_API_KEY");
    OpenAIBaseUrl = TEXT("https://api.openai.com/v1");
    OpenAIApiKeyName = TEXT("OPENAI_API_KEY");
    OnlineVideoProviderId = TEXT("seedance-video");
    Online3DProviderId = TEXT("meshy-3d");
}

FString UUEAssistSettings::ResolveModelPath(const FString& Path) const
{
    const FString Trimmed = Path.TrimStartAndEnd();
    if (Trimmed.IsEmpty() || !FPaths::IsRelative(Trimmed) || ModelsRootPath.Path.IsEmpty())
    {
        return Trimmed;
    }
    return FPaths::ConvertRelativePathToFull(FPaths::Combine(ModelsRootPath.Path, Trimmed));
}

FString UUEAssistSettings::GetCoderModel() const
{
    const FString Coder = ResolveModelPath(CoderModelPath.FilePath);
    return Coder.IsEmpty() ? GetMainModel() : Coder;
}

void UUEAssistSettings::RememberModel(const FString& Path)
{
    const FString Trimmed = Path.TrimStartAndEnd();
    if (Trimmed.IsEmpty())
    {
        return;
    }
    const FString Full = FPaths::ConvertRelativePathToFull(Trimmed);
    RecentModelPaths.RemoveAll([&Full](const FString& Known) { return Known.Equals(Full, ESearchCase::IgnoreCase); });
    RecentModelPaths.Insert(Full, 0);
    if (RecentModelPaths.Num() > 10)
    {
        RecentModelPaths.SetNum(10);
    }
}

UUEAssistProjectSettings::UUEAssistProjectSettings()
{
    AllowedContentRoots.Add(TEXT("/Game/UEAssist/AI_Sandbox"));
    AllowedSourceDirs.Add(TEXT("Source"));
    SoftRules.Add(TEXT("Réponds dans la langue de la demande de l'utilisateur."));
}

FString UUEAssistProjectSettings::GetPrimaryRoot() const
{
    for (const FString& Root : AllowedContentRoots)
    {
        FString Clean = Root.TrimStartAndEnd();
        while (Clean.EndsWith(TEXT("/")))
        {
            Clean.LeftChopInline(1);
        }
        // The first valid package root: a malformed entry higher in the list must not block every write.
        if (!Clean.IsEmpty() && FPackageName::IsValidLongPackageName(Clean))
        {
            return Clean;
        }
    }
    return FString();
}

void UUEAssistProjectSettings::ApplyPreset(EUEAssistRulePreset Preset)
{
    RulePreset = Preset;
    switch (Preset)
    {
    case EUEAssistRulePreset::Prudent:
        bConfirmBeforeWrite = true;
        bAllowDeletion = false;
        bAllowPythonScripts = false;
        bAllowCodeChanges = false;
        bConfirmCompile = true;
        MaxActorsPerTask = 100;
        MaxCorrectionAttempts = 2;
        break;
    case EUEAssistRulePreset::Standard:
        bConfirmBeforeWrite = true;
        bAllowDeletion = true;
        bAllowPythonScripts = true;
        bAllowCodeChanges = true;
        bConfirmCompile = true;
        MaxActorsPerTask = 200;
        MaxCorrectionAttempts = 3;
        break;
    case EUEAssistRulePreset::Libre:
        bConfirmBeforeWrite = false;
        bAllowDeletion = true;
        bAllowPythonScripts = true;
        bAllowCodeChanges = true;
        bConfirmCompile = false;
        MaxActorsPerTask = 500;
        MaxCorrectionAttempts = 3;
        break;
    default:
        break;
    }
}

#if WITH_EDITOR
void UUEAssistProjectSettings::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
    Super::PostEditChangeProperty(PropertyChangedEvent);
    const FName Changed = PropertyChangedEvent.GetMemberPropertyName();
    if (Changed == GET_MEMBER_NAME_CHECKED(UUEAssistProjectSettings, RulePreset))
    {
        ApplyPreset(RulePreset);
    }
    else if (Changed != GET_MEMBER_NAME_CHECKED(UUEAssistProjectSettings, SoftRules)
        && Changed != GET_MEMBER_NAME_CHECKED(UUEAssistProjectSettings, AllowedContentRoots)
        && Changed != GET_MEMBER_NAME_CHECKED(UUEAssistProjectSettings, AllowedSourceDirs)
        && Changed != GET_MEMBER_NAME_CHECKED(UUEAssistProjectSettings, bAllowOnlineProviders))
    {
        // A hand-edited hard rule no longer matches any preset.
        RulePreset = EUEAssistRulePreset::Custom;
    }
}
#endif
