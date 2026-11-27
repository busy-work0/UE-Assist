#pragma once

#include "CoreMinimal.h"
#include "UEAssistTypes.h"

UEASSISTEDITOR_API DECLARE_LOG_CATEGORY_EXTERN(LogUEAssist, Log, All);

/** Run journal in Saved/UE_ASSIST/logs (thread-safe, rotated at 5 MB). API keys are never written. */
class UEASSISTEDITOR_API FUEAssistRunLogger
{
public:
    static FString GetLogDir();
    static FString GetLogPath();
    static void Append(const FString& Line);
    static void LogResponse(const FString& Route, const FUEAssistRequest& Request, const FUEAssistResponse& Response);
};
