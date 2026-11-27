#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"

class SEditableTextBox;
class SWindow;

/** Small modal window to store API keys in the Windows credential store (never in project files). */
class SUEAssistKeysDialog : public SCompoundWidget
{
public:
    SLATE_BEGIN_ARGS(SUEAssistKeysDialog) {}
        SLATE_ARGUMENT(TArray<FString>, KeyNames)
        SLATE_ARGUMENT(TWeakPtr<SWindow>, ParentWindow)
    SLATE_END_ARGS()

    void Construct(const FArguments& InArgs);

    static void Open(const TArray<FString>& KeyNames);

private:
    FText GetSourceText() const;
    FReply OnSave();
    FReply OnRemove();
    FReply OnClose();

    TArray<TSharedPtr<FString>> Names;
    TSharedPtr<FString> SelectedName;
    TSharedPtr<SEditableTextBox> ValueBox;
    TWeakPtr<SWindow> Window;
    FText Feedback;
};
