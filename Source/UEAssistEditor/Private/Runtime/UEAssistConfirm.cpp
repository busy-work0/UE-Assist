#include "Runtime/UEAssistConfirm.h"

#include "Misc/MessageDialog.h"

namespace
{
    TOptional<bool>& ConfirmOverride()
    {
        static TOptional<bool> Override;
        return Override;
    }
}

namespace UEAssist
{
    bool Confirm(const FText& Title, const FText& Message)
    {
        if (ConfirmOverride().IsSet())
        {
            return ConfirmOverride().GetValue();
        }
        return FMessageDialog::Open(EAppMsgType::YesNo, Message, Title) == EAppReturnType::Yes;
    }

    void SetConfirmOverrideForTests(TOptional<bool> Answer)
    {
        ConfirmOverride() = Answer;
    }
}
