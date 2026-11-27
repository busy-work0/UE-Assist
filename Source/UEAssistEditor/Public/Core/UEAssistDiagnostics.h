#pragma once

#include "CoreMinimal.h"

struct FUEAssistDiagnostic
{
    FString File;
    int32 Line = 0;
    FString Severity;
    FString Code;
    FString Message;
};

namespace UEAssist::Diagnostics
{
    // Compiler (MSVC, clang), linker and UnrealHeaderTool messages found in a build log.
    UEASSISTEDITOR_API TArray<FUEAssistDiagnostic> Parse(const FString& LogText);
    UEASSISTEDITOR_API int32 CountErrors(const TArray<FUEAssistDiagnostic>& Diagnostics);
    // Compact text for the model: errors first, at most MaxItems lines.
    UEASSISTEDITOR_API FString Format(const TArray<FUEAssistDiagnostic>& Diagnostics, int32 MaxItems = 20);
}
