#pragma once

#include "CoreMinimal.h"

namespace UEAssist
{
    // Every user confirmation of the plugin goes through here: a modal Yes/No on the game thread, or a question in the
    // panel while an agent step runs (FConfirmInPanelScope).
    UEASSISTEDITOR_API bool Confirm(const FText& Title, const FText& Message);

    // Confirmations refused since the editor started. Read before and after an action, it tells a refusal by the user
    // apart from a failure of the action itself (the agent does not count refusals against the model).
    UEASSISTEDITOR_API uint32 GetRefusalCount();

    // Automation tests only: forces the answer of every confirmation. Not reachable from settings or network input.
    UEASSISTEDITOR_API void SetConfirmOverrideForTests(TOptional<bool> Answer);

    // A confirmation waiting for the user's answer in the panel.
    struct FConfirmRequest
    {
        FString Title;
        FString Message;
        // Level the action would write into (shown with the question).
        FString Level;

        // An approval is valid for this exact text in this level only: if what the action would do changes, or another
        // level is open, it asks again.
        FString Key() const { return Level + TEXT("\n") + Title + TEXT("\n") + Message; }
    };

    /**
     * While alive (game thread), Confirm opens no dialog. A request whose exact text was approved returns true; the
     * first other request becomes the pending one and returns false like a refusal, without being counted as one.
     * The caller asks the user in the panel, then runs the same action again with the answer. This needs actions that
     * change nothing before their confirmation, which is true of every agent tool. The test override answers first.
     */
    class UEASSISTEDITOR_API FConfirmInPanelScope : public FNoncopyable
    {
    public:
        FConfirmInPanelScope(TSet<FString> InApproved, FString InLevel);
        ~FConfirmInPanelScope();

        const TOptional<FConfirmRequest>& GetPending() const { return Pending; }
        // Whether the action reached a confirmation at all (approved or not).
        bool WasAsked() const { return bAsked; }

        // Answer of Confirm while this scope is the active one.
        bool Answer(const FText& Title, const FText& Message);

    private:
        TSet<FString> Approved;
        FString Level;
        TOptional<FConfirmRequest> Pending;
        bool bAsked = false;
        FConfirmInPanelScope* Previous = nullptr;
    };
}
