#include "Core/UEAssistProcess.h"

#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"

namespace UEAssist::Process
{
    bool ExecWithTimeout(const FString& Exe, const FString& Args, const FString& WorkingDir, double TimeoutSeconds, int32& OutReturnCode, FString& OutText)
    {
        OutReturnCode = -1;
        OutText.Reset();
        void* ReadPipe = nullptr;
        void* WritePipe = nullptr;
        if (!FPlatformProcess::CreatePipe(ReadPipe, WritePipe))
        {
            return false;
        }
        FProcHandle Handle = FPlatformProcess::CreateProc(*Exe, *Args, false, true, true, nullptr, 0,
            WorkingDir.IsEmpty() ? nullptr : *WorkingDir, WritePipe, nullptr);
        if (!Handle.IsValid())
        {
            FPlatformProcess::ClosePipe(ReadPipe, WritePipe);
            return false;
        }
        const double Deadline = FPlatformTime::Seconds() + TimeoutSeconds;
        bool bTimedOut = false;
        while (FPlatformProcess::IsProcRunning(Handle))
        {
            OutText += FPlatformProcess::ReadPipe(ReadPipe);
            if (FPlatformTime::Seconds() > Deadline)
            {
                bTimedOut = true;
                FPlatformProcess::TerminateProc(Handle, true);
                break;
            }
            FPlatformProcess::Sleep(0.01f);
        }
        OutText += FPlatformProcess::ReadPipe(ReadPipe);
        if (!bTimedOut)
        {
            FPlatformProcess::GetProcReturnCode(Handle, &OutReturnCode);
        }
        FPlatformProcess::CloseProc(Handle);
        FPlatformProcess::ClosePipe(ReadPipe, WritePipe);
        return !bTimedOut;
    }

    FString PowerShellPath()
    {
        return FPaths::Combine(FPlatformMisc::GetEnvironmentVariable(TEXT("SystemRoot")), TEXT("System32"), TEXT("WindowsPowerShell"), TEXT("v1.0"), TEXT("powershell.exe"));
    }

    bool LaunchToolScript(const FString& ScriptName, const FString& Arguments, FString& OutError)
    {
        const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("UEAssist"));
        if (!Plugin.IsValid())
        {
            OutError = TEXT("Plugin UE Assist introuvable.");
            return false;
        }
        const FString Script = FPaths::ConvertRelativePathToFull(FPaths::Combine(Plugin->GetBaseDir(), TEXT("Tools"), ScriptName));
        if (!FPaths::FileExists(Script))
        {
            OutError = FString::Printf(TEXT("Script introuvable : %s"), *Script);
            return false;
        }
        const FString Args = FString::Printf(TEXT("-NoProfile -ExecutionPolicy Bypass -NoExit -File \"%s\" %s"), *Script, *Arguments);
        const FProcHandle Handle = FPlatformProcess::CreateProc(*PowerShellPath(), *Args, true, false, false, nullptr, 0, nullptr, nullptr, nullptr);
        if (!Handle.IsValid())
        {
            OutError = TEXT("Impossible de lancer PowerShell.");
            return false;
        }
        return true;
    }

    FString QuoteArgument(const FString& Value)
    {
        FString Clean = Value.Replace(TEXT("\""), TEXT("'")).Replace(TEXT("\r"), TEXT(" ")).Replace(TEXT("\n"), TEXT(" "));
        // A trailing backslash would escape the closing quote.
        while (Clean.EndsWith(TEXT("\\")))
        {
            Clean.LeftChopInline(1);
        }
        return TEXT("\"") + Clean + TEXT("\"");
    }
}
