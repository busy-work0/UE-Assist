#include "SUEAssistKeysDialog.h"

#include "Framework/Application/SlateApplication.h"
#include "Framework/Docking/TabManager.h"
#include "Runtime/UEAssistCredentials.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SWindow.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "UEAssistKeysDialog"

void SUEAssistKeysDialog::Open(const TArray<FString>& KeyNames)
{
    const TSharedRef<SWindow> DialogWindow = SNew(SWindow)
        .Title(LOCTEXT("WindowTitle", "Clés API - UE Assist"))
        .ClientSize(FVector2D(620.0f, 230.0f))
        .SupportsMaximize(false)
        .SupportsMinimize(false);

    DialogWindow->SetContent(
        SNew(SUEAssistKeysDialog)
        .KeyNames(KeyNames)
        .ParentWindow(DialogWindow));

    FSlateApplication::Get().AddModalWindow(DialogWindow, FGlobalTabmanager::Get()->GetRootWindow());
}

void SUEAssistKeysDialog::Construct(const FArguments& InArgs)
{
    Window = InArgs._ParentWindow;
    for (const FString& Name : InArgs._KeyNames)
    {
        Names.Add(MakeShared<FString>(Name));
    }
    SelectedName = Names.Num() > 0 ? Names[0] : nullptr;

    ChildSlot
    [
        SNew(SBorder)
        .Padding(12.0f)
        [
            SNew(SVerticalBox)
            + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 10)
            [
                SNew(STextBlock)
                .AutoWrapText(true)
                .Text(LOCTEXT("Explain", "Les clés sont stockées dans le coffre d'identifiants Windows, jamais dans le projet. Une variable d'environnement du même nom reste prioritaire."))
            ]
            + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 8)
            [
                SNew(SHorizontalBox)
                + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 8, 0)
                [
                    SNew(STextBlock).Text(LOCTEXT("KeyName", "Clé"))
                ]
                + SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 12, 0)
                [
                    SNew(SComboBox<TSharedPtr<FString>>)
                    .OptionsSource(&Names)
                    .InitiallySelectedItem(SelectedName)
                    .OnGenerateWidget_Lambda([](TSharedPtr<FString> Item)
                    {
                        return SNew(STextBlock).Text(FText::FromString(Item.IsValid() ? *Item : FString()));
                    })
                    .OnSelectionChanged_Lambda([this](TSharedPtr<FString> Item, ESelectInfo::Type)
                    {
                        if (Item.IsValid())
                        {
                            SelectedName = Item;
                            Feedback = FText::GetEmpty();
                        }
                    })
                    [
                        SNew(STextBlock).Text_Lambda([this]() { return FText::FromString(SelectedName.IsValid() ? *SelectedName : FString()); })
                    ]
                ]
                + SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
                [
                    SNew(STextBlock).Text(this, &SUEAssistKeysDialog::GetSourceText)
                ]
            ]
            + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 8)
            [
                SAssignNew(ValueBox, SEditableTextBox)
                .IsPassword(true)
                .HintText(LOCTEXT("ValueHint", "Colle la clé ici"))
            ]
            + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 8)
            [
                SNew(SHorizontalBox)
                + SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
                [
                    SNew(SButton).Text(LOCTEXT("Save", "Enregistrer")).OnClicked(this, &SUEAssistKeysDialog::OnSave)
                ]
                + SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
                [
                    SNew(SButton).Text(LOCTEXT("Remove", "Supprimer du coffre")).OnClicked(this, &SUEAssistKeysDialog::OnRemove)
                ]
                + SHorizontalBox::Slot().AutoWidth()
                [
                    SNew(SButton).Text(LOCTEXT("Close", "Fermer")).OnClicked(this, &SUEAssistKeysDialog::OnClose)
                ]
            ]
            + SVerticalBox::Slot().AutoHeight()
            [
                SNew(STextBlock).Text_Lambda([this]() { return Feedback; }).AutoWrapText(true)
            ]
        ]
    ];
}

FText SUEAssistKeysDialog::GetSourceText() const
{
    if (!SelectedName.IsValid())
    {
        return LOCTEXT("NoKeys", "Aucune clé à configurer.");
    }
    EUEAssistKeySource Source = EUEAssistKeySource::None;
    FUEAssistCredentials::Get(*SelectedName, &Source);
    return FText::Format(LOCTEXT("SourceFormat", "État : {0}"), FUEAssistCredentials::DescribeSource(Source));
}

FReply SUEAssistKeysDialog::OnSave()
{
    if (!SelectedName.IsValid() || !ValueBox.IsValid())
    {
        return FReply::Handled();
    }
    FString Error;
    if (FUEAssistCredentials::Store(*SelectedName, ValueBox->GetText().ToString(), Error))
    {
        ValueBox->SetText(FText::GetEmpty());
        Feedback = LOCTEXT("Saved", "Clé enregistrée dans le coffre Windows.");
    }
    else
    {
        Feedback = FText::FromString(Error);
    }
    return FReply::Handled();
}

FReply SUEAssistKeysDialog::OnRemove()
{
    if (SelectedName.IsValid())
    {
        Feedback = FUEAssistCredentials::Remove(*SelectedName)
            ? LOCTEXT("Removed", "Clé supprimée du coffre Windows.")
            : LOCTEXT("NotRemoved", "Aucune clé de ce nom dans le coffre Windows.");
    }
    return FReply::Handled();
}

FReply SUEAssistKeysDialog::OnClose()
{
    if (const TSharedPtr<SWindow> Pinned = Window.Pin())
    {
        Pinned->RequestDestroyWindow();
    }
    return FReply::Handled();
}

#undef LOCTEXT_NAMESPACE
