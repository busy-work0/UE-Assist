#include "Runtime/UEAssistConfirm.h"

#include "Misc/MessageDialog.h"

namespace
{
    TOptional<bool>& ConfirmOverride()
    {
        static TOptional<bool> Override;
        return Override;
    }

    uint32& ConfirmRefusals()
    {
        static uint32 Count = 0;
        return Count;
    }

    UEAssist::FConfirmInPanelScope*& ActiveScope()
    {
        static UEAssist::FConfirmInPanelScope* Scope = nullptr;
        return Scope;
    }
}

namespace UEAssist
{
    bool Confirm(const FText& Title, const FText& Message)
    {
        if (!ConfirmOverride().IsSet() && ActiveScope())
        {
            // Asked in the panel: approved, or pending (not a refusal of the user).
            return ActiveScope()->Answer(Title, Message);
        }
        const bool bYes = ConfirmOverride().IsSet() ? ConfirmOverride().GetValue()
            : FMessageDialog::Open(EAppMsgType::YesNo, Message, Title) == EAppReturnType::Yes;
        ConfirmRefusals() += bYes ? 0u : 1u;
        return bYes;
    }

    uint32 GetRefusalCount()
    {
        return ConfirmRefusals();
    }

    void SetConfirmOverrideForTests(TOptional<bool> Answer)
    {
        ConfirmOverride() = Answer;
    }

    FConfirmInPanelScope::FConfirmInPanelScope(TSet<FString> InApproved, FString InLevel)
        : Approved(MoveTemp(InApproved))
        , Level(MoveTemp(InLevel))
    {
        check(IsInGameThread());
        Previous = ActiveScope();
        ActiveScope() = this;
    }

    FConfirmInPanelScope::~FConfirmInPanelScope()
    {
        ActiveScope() = Previous;
    }

    bool FConfirmInPanelScope::Answer(const FText& Title, const FText& Message)
    {
        bAsked = true;
        FConfirmRequest Request{ Title.ToString(), Message.ToString(), Level };
        if (Approved.Contains(Request.Key()))
        {
            return true;
        }
        // Only the first question is kept: the action stops at it, and runs again once the user answered.
        if (!Pending.IsSet())
        {
            Pending = MoveTemp(Request);
        }
        return false;
    }
}
