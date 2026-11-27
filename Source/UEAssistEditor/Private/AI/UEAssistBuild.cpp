#include "AI/UEAssistBuild.h"

#include "Core/UEAssistDiagnostics.h"
#include "Core/UEAssistJson.h"
#include "UEAssistSettings.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "Misc/OutputDevice.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"
#include "Modules/ModuleManager.h"

#if WITH_LIVE_CODING
#include "ILiveCodingModule.h"
#endif

namespace
{
#if WITH_LIVE_CODING
    // Live Coding compiles off the game thread and reports through LogLiveCoding.
    class FLiveCodingCollector : public FOutputDevice
    {
    public:
        virtual void Serialize(const TCHAR* V, ELogVerbosity::Type Verbosity, const FName& Category) override
        {
            static const FName LiveCodingCategory(TEXT("LogLiveCoding"));
            if (Category == LiveCodingCategory)
            {
                FScopeLock Lock(&Mutex);
                Output += V;
                Output += TEXT("\n");
            }
        }
        virtual bool CanBeUsedOnAnyThread() const override { return true; }
        FString Take()
        {
            FScopeLock Lock(&Mutex);
            return MoveTemp(Output);
        }
    private:
        FCriticalSection Mutex;
        FString Output;
    };
#endif

    TArray<FString> UbtLogCandidates()
    {
        return {
            FPaths::Combine(FPlatformMisc::GetEnvironmentVariable(TEXT("LOCALAPPDATA")), TEXT("UnrealBuildTool"), TEXT("Log.txt")),
            FPaths::Combine(FPaths::EngineDir(), TEXT("Programs"), TEXT("UnrealBuildTool"), TEXT("Log.txt"))
        };
    }
}

namespace UEAssist::Build
{
    bool IsCodeProject()
    {
        TArray<FString> Targets;
        IFileManager::Get().FindFiles(Targets, *FPaths::Combine(FPaths::ProjectDir(), TEXT("Source"), TEXT("*.Target.cs")), true, false);
        return Targets.Num() > 0;
    }

    FString GetEditorTargetName()
    {
        const FString Configured = GetDefault<UUEAssistSettings>()->CppTargetName.TrimStartAndEnd();
        if (!Configured.IsEmpty())
        {
            return Configured;
        }
        TArray<FString> Targets;
        IFileManager::Get().FindFiles(Targets, *FPaths::Combine(FPaths::ProjectDir(), TEXT("Source"), TEXT("*Editor.Target.cs")), true, false);
        if (Targets.Num() > 0)
        {
            FString Name = FPaths::GetBaseFilename(Targets[0]);
            Name.RemoveFromEnd(TEXT(".Target"));
            return Name;
        }
        return FString(FApp::GetProjectName()) + TEXT("Editor");
    }

    bool IsLiveCodingReady()
    {
#if WITH_LIVE_CODING
        const ILiveCodingModule* LiveCoding = FModuleManager::GetModulePtr<ILiveCodingModule>(LIVE_CODING_MODULE_NAME);
        // Enabled in the preferences but not started yet (manual start, unattended session): Compile() starts it.
        return LiveCoding && (LiveCoding->IsEnabledForSession() || (LiveCoding->IsEnabledByDefault() && LiveCoding->CanEnableForSession()));
#else
        return false;
#endif
    }

    FUEAssistCompileResult CompileWithLiveCoding()
    {
        FUEAssistCompileResult Result;
#if WITH_LIVE_CODING
        ILiveCodingModule* LiveCoding = FModuleManager::GetModulePtr<ILiveCodingModule>(LIVE_CODING_MODULE_NAME);
        if (!LiveCoding || !IsLiveCodingReady())
        {
            return Result;
        }

        TMap<FString, FDateTime> LogTimes;
        for (const FString& Log : UbtLogCandidates())
        {
            LogTimes.Add(Log, IFileManager::Get().GetTimeStamp(*Log));
        }

        FLiveCodingCollector Collector;
        GLog->AddOutputDevice(&Collector);
        ELiveCodingCompileResult CompileResult = ELiveCodingCompileResult::NotStarted;
        // The returned bool is also false when the compile ran and failed: only the result code tells them apart.
        LiveCoding->Compile(ELiveCodingCompileFlags::WaitForCompletion, &CompileResult);
        GLog->RemoveOutputDevice(&Collector);
        Result.Output = Collector.Take();

        // Only a UBT log written by this compile may contribute diagnostics.
        for (const TPair<FString, FDateTime>& Pair : LogTimes)
        {
            const FDateTime After = IFileManager::Get().GetTimeStamp(*Pair.Key);
            FString LogText;
            if (After != FDateTime::MinValue() && After != Pair.Value && FFileHelper::LoadFileToString(LogText, *Pair.Key, FFileHelper::EHashOptions::None, FILEREAD_AllowWrite))
            {
                Result.Output += TEXT("\n") + LogText;
            }
        }
        Result.Diagnostics = Diagnostics::Format(Diagnostics::Parse(Result.Output));

        if (CompileResult == ELiveCodingCompileResult::NotStarted || CompileResult == ELiveCodingCompileResult::CompileStillActive
            || CompileResult == ELiveCodingCompileResult::InProgress)
        {
            Result.Outcome = EUEAssistCompileOutcome::Unavailable;
        }
        else
        {
            Result.Outcome = (CompileResult == ELiveCodingCompileResult::Success || CompileResult == ELiveCodingCompileResult::NoChanges)
                ? EUEAssistCompileOutcome::Succeeded : EUEAssistCompileOutcome::Failed;
        }
#endif
        return Result;
    }

    FString GetBuildLogPath(const FString& TaskId)
    {
        return FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("UE_ASSIST"), TEXT("builds"), TaskId + TEXT(".log")));
    }

    bool LaunchExternalRebuild(const FString& TaskId, bool bRelaunch, uint32 EditorProcessId, const TArray<FString>& ChangedFiles, FString& OutError)
    {
        const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("UEAssist"));
        const FString Script = Plugin.IsValid() ? FPaths::ConvertRelativePathToFull(FPaths::Combine(Plugin->GetBaseDir(), TEXT("Resources"), TEXT("Scripts"), TEXT("UEAssist-Rebuild.ps1"))) : FString();
        if (Script.IsEmpty() || !FPaths::FileExists(Script))
        {
            OutError = TEXT("Script de recompilation introuvable (Resources/Scripts/UEAssist-Rebuild.ps1).");
            return false;
        }
        const FString Log = GetBuildLogPath(TaskId);
        IFileManager::Get().MakeDirectory(*FPaths::GetPath(Log), true);
        IFileManager::Get().Delete(*(Log + TEXT(".result.json")), false, true, true);
        TArray<FString> FullPaths;
        for (const FString& File : ChangedFiles)
        {
            FullPaths.Add(FPaths::ConvertRelativePathToFull(File).Replace(TEXT("/"), TEXT("\\")));
        }
        FFileHelper::SaveStringArrayToFile(FullPaths, *(Log + TEXT(".files.txt")), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);

        const FString Args = FString::Printf(TEXT("-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File \"%s\" -EditorPid %u -EngineDir \"%s\" -Project \"%s\" -Target \"%s\" -Log \"%s\" -Relaunch %d"),
            *Script, EditorProcessId,
            *FPaths::ConvertRelativePathToFull(FPaths::EngineDir()),
            *FPaths::ConvertRelativePathToFull(FPaths::GetProjectFilePath()),
            *GetEditorTargetName(), *Log, bRelaunch ? 1 : 0);
        // Unreal's CreateProc does not search PATH: the full path is required.
        const FString PowerShell = FPaths::Combine(FPlatformMisc::GetEnvironmentVariable(TEXT("SystemRoot")), TEXT("System32"), TEXT("WindowsPowerShell"), TEXT("v1.0"), TEXT("powershell.exe"));
        const FProcHandle Handle = FPlatformProcess::CreateProc(*PowerShell, *Args, true, true, true, nullptr, 0, nullptr, nullptr, nullptr);
        if (!Handle.IsValid())
        {
            OutError = TEXT("Impossible de lancer PowerShell pour la recompilation.");
            return false;
        }
        return true;
    }

    EUEAssistExternalBuild ReadExternalResult(const FString& TaskId, FString& OutDiagnostics)
    {
        const FString Log = GetBuildLogPath(TaskId);
        FString ResultText;
        if (!FFileHelper::LoadFileToString(ResultText, *(Log + TEXT(".result.json"))))
        {
            return EUEAssistExternalBuild::Pending;
        }
        const TSharedPtr<FJsonObject> Result = Json::Parse(ResultText);
        int32 ExitCode = -1;
        bool bSkipped = false;
        if (Result.IsValid())
        {
            Result->TryGetNumberField(TEXT("exit_code"), ExitCode);
            Result->TryGetBoolField(TEXT("skipped"), bSkipped);
        }
        if (bSkipped)
        {
            OutDiagnostics = TEXT("Compilation non lancée : l'éditeur ne s'est pas fermé.");
            return EUEAssistExternalBuild::Skipped;
        }
        if (ExitCode == -3)
        {
            // Not a compiler error: nothing for the model to fix, the user decides.
            OutDiagnostics = TEXT("Unreal Build Tool n'a pas recompilé les fichiers modifiés (« Target is up to date »), même après une seconde tentative : relance la compilation à la main.");
            return EUEAssistExternalBuild::Skipped;
        }
        FString LogText;
        FFileHelper::LoadFileToString(LogText, *Log);
        const TArray<FUEAssistDiagnostic> Parsed = Diagnostics::Parse(LogText);
        const bool bSucceeded = ExitCode == 0 && Diagnostics::CountErrors(Parsed) == 0;
        OutDiagnostics = Diagnostics::Format(Parsed);
        if (!bSucceeded && OutDiagnostics.IsEmpty())
        {
            OutDiagnostics = LogText.Right(1500);
        }
        return bSucceeded ? EUEAssistExternalBuild::Succeeded : EUEAssistExternalBuild::Failed;
    }
}
