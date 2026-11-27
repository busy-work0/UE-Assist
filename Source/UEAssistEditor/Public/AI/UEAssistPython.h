#pragma once

#include "CoreMinimal.h"

struct FUEAssistPythonResult
{
    bool bAvailable = true;
    bool bSuccess = false;
    FString Output;
    FString Error;
};

/** Editor Python execution for the script correction loop. */
namespace UEAssist::Python
{
    UEASSISTEDITOR_API bool IsAvailable();
    // Runs the script on the game thread inside one undoable transaction and captures its log and exception.
    UEASSISTEDITOR_API FUEAssistPythonResult Run(const FString& Script, const FString& TransactionLabel);
    // Patterns shown as warnings next to the script. The user's review before APPLIQUER remains the real safeguard.
    UEASSISTEDITOR_API TArray<FString> FindRiskyPatterns(const FString& Script);
}
