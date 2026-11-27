#pragma once

#include "CoreMinimal.h"

namespace UEAssist
{
    // Every user confirmation of the plugin goes through here (modal Yes/No on the game thread).
    UEASSISTEDITOR_API bool Confirm(const FText& Title, const FText& Message);

    // Confirmations refused since the editor started. Read before and after an action, it tells a refusal by the user
    // apart from a failure of the action itself (the agent does not count refusals against the model).
    UEASSISTEDITOR_API uint32 GetRefusalCount();

    // Automation tests only: forces the answer of every confirmation. Not reachable from settings or network input.
    UEASSISTEDITOR_API void SetConfirmOverrideForTests(TOptional<bool> Answer);
}
