#pragma once

#include "CoreMinimal.h"

namespace UEAssist::Process
{
    // Runs a short command line tool and captures stdout + stderr. A tool that does not return within TimeoutSeconds
    // is killed, so a hung executable cannot block the caller. False when it did not start or timed out.
    UEASSISTEDITOR_API bool ExecWithTimeout(const FString& Exe, const FString& Args, const FString& WorkingDir, double TimeoutSeconds, int32& OutReturnCode, FString& OutText);

    // Full path of Windows PowerShell (CreateProc does not search PATH).
    UEASSISTEDITOR_API FString PowerShellPath();

    // Opens a visible PowerShell window running a script of the plugin's Tools folder (the window stays open at the end).
    UEASSISTEDITOR_API bool LaunchToolScript(const FString& ScriptName, const FString& Arguments, FString& OutError);

    // Quotes one command line argument (Windows rules); embedded quotes and line breaks are replaced, not escaped.
    UEASSISTEDITOR_API FString QuoteArgument(const FString& Value);
}
