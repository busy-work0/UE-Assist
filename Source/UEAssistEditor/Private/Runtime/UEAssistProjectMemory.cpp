#include "Runtime/UEAssistProjectMemory.h"

#include "Core/UEAssistJson.h"
#include "UEAssistSettings.h"
#include "HAL/FileManager.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/App.h"
#include "Misc/EngineVersion.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Runtime/UEAssistRunLogger.h"

namespace
{
    bool WriteJson(const FString& Path, const TSharedRef<FJsonObject>& Object, FString& OutError)
    {
        if (!FFileHelper::SaveStringToFile(UEAssist::Json::Serialize(Object), *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
        {
            OutError = FString::Printf(TEXT("Écriture impossible : %s"), *Path);
            return false;
        }
        return true;
    }

    TSharedRef<FJsonObject> ObjectWithEmptyArray(const TCHAR* Field)
    {
        TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();
        Object->SetArrayField(Field, TArray<TSharedPtr<FJsonValue>>());
        return Object;
    }
}

namespace
{
    FString MemoryRootOverride;
}

void FUEAssistProjectMemory::SetRootForTests(const FString& Root)
{
    MemoryRootOverride = Root;
}

FString FUEAssistProjectMemory::GetMemoryRoot()
{
    return MemoryRootOverride.IsEmpty() ? FPaths::Combine(FPaths::ProjectDir(), TEXT("UE_ASSIST")) : MemoryRootOverride;
}

FString FUEAssistProjectMemory::GetProvidersDir()
{
    return FPaths::Combine(GetMemoryRoot(), TEXT("providers"));
}

FString FUEAssistProjectMemory::GetPluginProvidersDir()
{
    const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("UEAssist"));
    return Plugin.IsValid() ? FPaths::Combine(Plugin->GetBaseDir(), TEXT("Resources"), TEXT("Providers")) : FString();
}

bool FUEAssistProjectMemory::Exists()
{
    return IFileManager::Get().DirectoryExists(*GetMemoryRoot());
}

bool FUEAssistProjectMemory::EnsureScaffold(FString& OutError)
{
    IFileManager& FileManager = IFileManager::Get();
    const FString Root = GetMemoryRoot();
    if (!FileManager.MakeDirectory(*GetProvidersDir(), true))
    {
        OutError = FString::Printf(TEXT("Création impossible : %s"), *GetProvidersDir());
        FUEAssistRunLogger::Append(OutError);
        return false;
    }

    const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("UEAssist"));
    TSharedRef<FJsonObject> Manifest = MakeShared<FJsonObject>();
    Manifest->SetStringField(TEXT("project"), FApp::GetProjectName());
    Manifest->SetStringField(TEXT("engine_version"), FEngineVersion::Current().ToString(EVersionComponent::Patch));
    Manifest->SetStringField(TEXT("plugin_version"), Plugin.IsValid() ? Plugin->GetDescriptor().VersionName : FString());
    Manifest->SetNumberField(TEXT("schema_version"), 1);
    TArray<TSharedPtr<FJsonValue>> Roots;
    for (const FString& AllowedRoot : GetDefault<UUEAssistProjectSettings>()->AllowedContentRoots)
    {
        Roots.Add(MakeShared<FJsonValueString>(AllowedRoot));
    }
    Manifest->SetArrayField(TEXT("allowed_roots"), Roots);

    const TArray<TPair<FString, TSharedRef<FJsonObject>>> Files = {
        { TEXT("project_manifest.json"), Manifest },
        { TEXT("canon.json"), ObjectWithEmptyArray(TEXT("rules")) },
        { TEXT("architecture.json"), ObjectWithEmptyArray(TEXT("modules")) },
        { TEXT("task_state.json"), ObjectWithEmptyArray(TEXT("tasks")) },
        { TEXT("asset_registry.json"), ObjectWithEmptyArray(TEXT("assets")) },
        { TEXT("decisions.json"), ObjectWithEmptyArray(TEXT("decisions")) },
        { TEXT("tests.json"), ObjectWithEmptyArray(TEXT("tests")) },
        { TEXT("ai_assets.json"), ObjectWithEmptyArray(TEXT("assets")) }
    };

    for (const TPair<FString, TSharedRef<FJsonObject>>& File : Files)
    {
        const FString Path = FPaths::Combine(Root, File.Key);
        if (!FPaths::FileExists(Path) && !WriteJson(Path, File.Value, OutError))
        {
            FUEAssistRunLogger::Append(OutError);
            return false;
        }
    }

    // The bundled provider files are not copied here: a copy would override them for good and hide every later fix of
    // the plugin. A project overrides a provider by putting its own file (same id) in UE_ASSIST/providers.
    return true;
}

FString FUEAssistProjectMemory::BuildPromptContext()
{
    TArray<FString> Rules;
    for (const FString& Rule : GetDefault<UUEAssistProjectSettings>()->SoftRules)
    {
        if (!Rule.TrimStartAndEnd().IsEmpty())
        {
            Rules.Add(Rule.TrimStartAndEnd());
        }
    }

    FString CanonText;
    if (FFileHelper::LoadFileToString(CanonText, *FPaths::Combine(GetMemoryRoot(), TEXT("canon.json"))))
    {
        const TSharedPtr<FJsonObject> Canon = UEAssist::Json::Parse(CanonText);
        const TArray<TSharedPtr<FJsonValue>>* CanonRules = nullptr;
        if (Canon.IsValid() && Canon->TryGetArrayField(TEXT("rules"), CanonRules))
        {
            for (const TSharedPtr<FJsonValue>& Rule : *CanonRules)
            {
                FString Text;
                if (Rule->TryGetString(Text) || (Rule->Type == EJson::Object && Rule->AsObject()->TryGetStringField(TEXT("text"), Text)))
                {
                    Rules.Add(TEXT("[Canon] ") + Text);
                }
            }
        }
    }

    if (Rules.IsEmpty())
    {
        return FString();
    }
    return TEXT("PROJECT RULES (must be respected):\n- ") + FString::Join(Rules, TEXT("\n- "));
}

bool FUEAssistProjectMemory::AppendProvenance(const FString& AssetPath, const FString& Source, const FString& Model, const FString& Prompt, const FString& License, FString& OutError)
{
    if (!EnsureScaffold(OutError))
    {
        return false;
    }

    const FString Path = FPaths::Combine(GetMemoryRoot(), TEXT("ai_assets.json"));
    FString Existing;
    const bool bExists = FFileHelper::LoadFileToString(Existing, *Path);
    TSharedPtr<FJsonObject> Root = UEAssist::Json::Parse(Existing);
    TArray<TSharedPtr<FJsonValue>> Assets;
    const TArray<TSharedPtr<FJsonValue>>* Current = nullptr;
    if (bExists && !Existing.TrimStartAndEnd().IsEmpty() && (!Root.IsValid() || !Root->TryGetArrayField(TEXT("assets"), Current)))
    {
        // The provenance record is shared and reviewed: a damaged file (merge conflict, hand edit) is never overwritten.
        OutError = FString::Printf(TEXT("%s est illisible : corrige-le avant l'import (la provenance n'a pas été enregistrée)."), *Path);
        FUEAssistRunLogger::Append(OutError);
        return false;
    }
    if (!Root.IsValid())
    {
        Root = MakeShared<FJsonObject>();
    }
    if (Current)
    {
        Assets = *Current;
    }

    TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
    Entry->SetStringField(TEXT("asset"), AssetPath);
    Entry->SetStringField(TEXT("source"), Source);
    Entry->SetStringField(TEXT("model"), Model);
    Entry->SetStringField(TEXT("prompt"), Prompt);
    Entry->SetStringField(TEXT("license"), License);
    Entry->SetStringField(TEXT("created_utc"), FDateTime::UtcNow().ToIso8601());
    Assets.Add(MakeShared<FJsonValueObject>(Entry));
    Root->SetArrayField(TEXT("assets"), Assets);

    return WriteJson(Path, Root.ToSharedRef(), OutError);
}

bool FUEAssistProjectMemory::ExportAssetsReport(FString& OutPath, FString& OutError)
{
    FString Text;
    if (!FFileHelper::LoadFileToString(Text, *FPaths::Combine(GetMemoryRoot(), TEXT("ai_assets.json"))))
    {
        OutError = TEXT("Aucun asset généré enregistré pour l'instant (UE_ASSIST/ai_assets.json absent).");
        return false;
    }
    const TSharedPtr<FJsonObject> Root = UEAssist::Json::Parse(Text);
    const TArray<TSharedPtr<FJsonValue>>* Assets = nullptr;
    if (!Root.IsValid() || !Root->TryGetArrayField(TEXT("assets"), Assets) || !Assets)
    {
        OutError = TEXT("ai_assets.json illisible.");
        return false;
    }

    auto Cell = [](const FString& Value)
    {
        return Value.Replace(TEXT("|"), TEXT("/")).Replace(TEXT("\r"), TEXT(" ")).Replace(TEXT("\n"), TEXT(" ")).Left(160);
    };
    int32 Present = 0;
    FString Rows;
    for (const TSharedPtr<FJsonValue>& Value : *Assets)
    {
        const TSharedPtr<FJsonObject> Entry = Value.IsValid() ? Value->AsObject() : nullptr;
        if (!Entry.IsValid())
        {
            continue;
        }
        const FString Asset = Entry->GetStringField(TEXT("asset"));
        const bool bExists = FPackageName::DoesPackageExist(FPackageName::ObjectPathToPackageName(Asset));
        Present += bExists ? 1 : 0;
        Rows += FString::Printf(TEXT("| %s | %s | %s | %s | %s | %s | %s |\n"), *Cell(Asset), bExists ? TEXT("oui") : TEXT("non"),
            *Cell(Entry->GetStringField(TEXT("source"))), *Cell(Entry->GetStringField(TEXT("model"))), *Cell(Entry->GetStringField(TEXT("license"))),
            *Cell(Entry->GetStringField(TEXT("created_utc"))), *Cell(Entry->GetStringField(TEXT("prompt"))));
    }

    const FString Report = FString::Printf(TEXT(
        "# Assets générés par IA - %s\n\n"
        "Rapport du %s. %d entrée(s), %d asset(s) encore présent(s) dans le projet (présence vérifiée sur disque).\n"
        "Vérifie la licence de chaque fournisseur avant une publication commerciale.\n\n"
        "| Asset | Présent | Source | Modèle | Licence | Créé (UTC) | Prompt |\n"
        "|---|---|---|---|---|---|---|\n%s"),
        FApp::GetProjectName(), *FDateTime::Now().ToString(TEXT("%Y-%m-%d %H:%M")), Assets->Num(), Present, *Rows);
    OutPath = FPaths::ConvertRelativePathToFull(FPaths::Combine(GetMemoryRoot(), TEXT("reports"), FString::Printf(TEXT("ai_assets_%s.md"), *FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S")))));
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(OutPath), true);
    if (!FFileHelper::SaveStringToFile(Report, *OutPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
    {
        OutError = TEXT("Impossible d'écrire ") + OutPath;
        return false;
    }
    return true;
}
