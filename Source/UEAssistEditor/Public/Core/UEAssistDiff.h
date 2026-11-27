#pragma once

#include "CoreMinimal.h"

namespace UEAssist::Diff
{
    struct FStats
    {
        int32 Added = 0;
        int32 Removed = 0;
    };

    UEASSISTEDITOR_API TArray<FString> SplitLines(const FString& Text);

    // Unified diff (3 lines of context) between two versions of a file; empty when identical.
    // Very large files fall back to a one-line summary instead of a line diff.
    UEASSISTEDITOR_API FString Unified(const FString& OldText, const FString& NewText, const FString& Path, FStats* OutStats = nullptr, int32 Context = 3);
}
