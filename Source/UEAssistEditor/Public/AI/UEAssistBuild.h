#pragma once

#include "CoreMinimal.h"

enum class EUEAssistCompileOutcome : uint8
{
    Succeeded,
    Failed,
    Unavailable
};

enum class EUEAssistExternalBuild : uint8
{
    Pending,
    Succeeded,
    Failed,
    // The editor was not closed, so the helper did not build.
    Skipped
};

struct FUEAssistCompileResult
{
    EUEAssistCompileOutcome Outcome = EUEAssistCompileOutcome::Unavailable;
    FString Diagnostics;
    FString Output;
};

/** Compilation for the C++ correction loop: Live Coding in the editor, or an external rebuild that restarts it. */
namespace UEAssist::Build
{
    UEASSISTEDITOR_API bool IsCodeProject();
    UEASSISTEDITOR_API FString GetEditorTargetName();
    UEASSISTEDITOR_API bool IsLiveCodingReady();

    // Blocking: waits for Live Coding and returns compiler diagnostics (same capture as Epic's LiveCodingToolset).
    UEASSISTEDITOR_API FUEAssistCompileResult CompileWithLiveCoding();

    UEASSISTEDITOR_API FString GetBuildLogPath(const FString& TaskId);
    // Starts the helper (Resources/Scripts/UEAssist-Rebuild.ps1) that waits for this editor to exit,
    // builds the editor target, writes <log>.result.json and relaunches the editor when bRelaunch is true.
    // ChangedFiles: absolute paths written by the task; the helper refreshes their timestamps and refuses an « up to date » build.
    UEASSISTEDITOR_API bool LaunchExternalRebuild(const FString& TaskId, bool bRelaunch, uint32 EditorProcessId, const TArray<FString>& ChangedFiles, FString& OutError);
    // Pending while the external build has not produced its result file.
    UEASSISTEDITOR_API EUEAssistExternalBuild ReadExternalResult(const FString& TaskId, FString& OutDiagnostics);
}
