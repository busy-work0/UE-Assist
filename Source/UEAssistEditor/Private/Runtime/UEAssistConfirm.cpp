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
}

namespace UEAssist
{
    bool Confirm(const FText& Title, const FText& Message)
    {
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
}
