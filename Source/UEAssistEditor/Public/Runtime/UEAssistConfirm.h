#pragma once

#include "CoreMinimal.h"

namespace UEAssist
{
    // Every user confirmation of the plugin goes through here (modal Yes/No on the game thread).
    UEASSISTEDITOR_API bool Confirm(const FText& Title, const FText& Message);

    // Automation tests only: forces the answer of every confirmation. Not reachable from settings or network input.
    UEASSISTEDITOR_API void SetConfirmOverrideForTests(TOptional<bool> Answer);
}
