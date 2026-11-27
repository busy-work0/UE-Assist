#pragma once

#include "CoreMinimal.h"
#include "AI/UEAssistProposal.h"

/**
 * Source file changes proposed by the model: path rules, diff, backup before writing and rollback.
 * Every function takes the project directory explicitly so it can be tested on a temporary folder.
 */
namespace UEAssist::Files
{
    // Normalizes a model-provided path ("Source\\Test\\A.cpp", "./Source/Test/A.cpp") and checks the project rules:
    // inside an allowed source directory, C++ source or header only, no "..", no build or project files.
    UEASSISTEDITOR_API bool ValidatePath(const FString& RawPath, const TArray<FString>& AllowedDirs, FString& OutRelative, FString& OutError);

    // Fills OldContent / bExisted from disk.
    UEASSISTEDITOR_API void LoadCurrent(const FString& BaseDir, TArray<FUEAssistFileChange>& Files);
    UEASSISTEDITOR_API FString BuildDiff(const TArray<FUEAssistFileChange>& Files);

    // Copies current versions under BackupRoot/<TaskId>/ (with a manifest), then writes the new contents.
    UEASSISTEDITOR_API bool Apply(const FString& BaseDir, const FString& BackupRoot, const FString& TaskId, const TArray<FUEAssistFileChange>& Files, FString& OutError);
    UEASSISTEDITOR_API bool HasBackup(const FString& BackupRoot, const FString& TaskId);
    // Restores the files of a task: previous content back, files created by the task deleted.
    UEASSISTEDITOR_API bool Rollback(const FString& BaseDir, const FString& BackupRoot, const FString& TaskId, FString& OutMessage);

    UEASSISTEDITOR_API TArray<FString> ListSourceFiles(const FString& BaseDir, const TArray<FString>& AllowedDirs, int32 MaxFiles = 200);
    // True when only existing .cpp files change: Live Coding can patch them without restarting the editor.
    UEASSISTEDITOR_API bool OnlyExistingImplementationFiles(const TArray<FUEAssistFileChange>& Files);

    UEASSISTEDITOR_API FString DefaultBackupRoot();
}
