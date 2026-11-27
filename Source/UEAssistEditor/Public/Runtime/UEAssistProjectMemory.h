#pragma once

#include "CoreMinimal.h"

/**
 * Shared project memory under <Project>/UE_ASSIST (versioned, no secrets).
 * Nothing is created at editor startup: the scaffold is written on explicit request or when a generated asset needs provenance.
 */
class UEASSISTEDITOR_API FUEAssistProjectMemory
{
public:
    static FString GetMemoryRoot();
    // Automation tests write provenance and scaffolds elsewhere than the project's memory (empty = project).
    static void SetRootForTests(const FString& Root);
    static FString GetProvidersDir();
    static FString GetPluginProvidersDir();
    static bool Exists();
    static bool EnsureScaffold(FString& OutError);

    // Soft rules from the project settings plus canon.json rules, appended to every system prompt.
    static FString BuildPromptContext();

    static bool AppendProvenance(const FString& AssetPath, const FString& Source, const FString& Model, const FString& Prompt, const FString& License, FString& OutError);

    // Markdown report of every generated asset (source, model, license, prompt, still in the project or not),
    // written to UE_ASSIST/reports/ for a legal or publishing review.
    static bool ExportAssetsReport(FString& OutPath, FString& OutError);
};
