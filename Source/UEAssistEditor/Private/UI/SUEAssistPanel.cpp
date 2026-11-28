#include "UI/SUEAssistPanel.h"

#include "AI/AgentOrchestrator.h"
#include "AI/LocalLlamaServer.h"
#include "AI/UEAssistLlamaBuilds.h"
#include "Core/UEAssistAttachments.h"
#include "Core/UEAssistGguf.h"
#include "Core/UEAssistModelLibrary.h"
#include "Extension/UEAssistExtension.h"
#include "Misc/MessageDialog.h"
#include "Widgets/Input/SHyperlink.h"
#include "Widgets/SWindow.h"
#include "Core/UEAssistTuning.h"
#include "DesktopPlatformModule.h"
#include "Framework/Application/SlateApplication.h"
#include "Media/LocalImageGenerator.h"
#include "Misc/Guid.h"
#include "UEAssistSettings.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Interfaces/IPluginManager.h"
#include "ISettingsModule.h"
#include "Media/OnlineMediaJobProvider.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "Runtime/UEAssistCapabilityStats.h"
#include "Runtime/UEAssistFileChanges.h"
#include "Runtime/UEAssistOnlineSession.h"
#include "Runtime/UEAssistProjectMemory.h"
#include "Runtime/UEAssistRunLogger.h"
#include "Styling/AppStyle.h"
#include "Tools/UEAssistToolRegistry.h"
#include "SUEAssistKeysDialog.h"
#include "SUEAssistWizard.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/Input/SMultiLineEditableTextBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Views/STableRow.h"

#define LOCTEXT_NAMESPACE "UEAssistPanel"

namespace
{
    constexpr int32 MaxOutputChars = 200000;

    FUEAssistPanelOptionPtr MakeOption(const FText& Label, int32 Value)
    {
        FUEAssistPanelOptionPtr Option = MakeShared<FUEAssistPanelOption>();
        Option->Label = Label;
        Option->Value = Value;
        return Option;
    }

    TSharedRef<STextBlock> MakeLabel(const FText& Text)
    {
        return SNew(STextBlock).Text(Text);
    }

    const TCHAR* WorkLabel(EUEAssistWorkType WorkType)
    {
        switch (WorkType)
        {
        case EUEAssistWorkType::UnrealActions: return TEXT("actions");
        case EUEAssistWorkType::PythonScript: return TEXT("python");
        case EUEAssistWorkType::CppCode: return TEXT("c++");
        case EUEAssistWorkType::Image: return TEXT("image");
        case EUEAssistWorkType::Video: return TEXT("vidéo");
        case EUEAssistWorkType::Model3D: return TEXT("3d");
        case EUEAssistWorkType::Agent: return TEXT("agent");
        default: return TEXT("texte");
        }
    }
}

SUEAssistPanel::~SUEAssistPanel()
{
    if (Orchestrator.IsValid())
    {
        Orchestrator->OnTaskChunk.Remove(ChunkHandle);
        Orchestrator->OnTaskStatus.Remove(StatusHandle);
        Orchestrator->OnTaskFinished.Remove(FinishedHandle);
        Orchestrator->OnQueueChanged.Remove(QueueHandle);
    }
}

void SUEAssistPanel::Construct(const FArguments& InArgs)
{
    Orchestrator = InArgs._Orchestrator;
    ToolRegistry = InArgs._ToolRegistry;
    LocalServer = InArgs._LocalServer;
    OnlineMedia = InArgs._OnlineMedia;
    BuildOptions();

    const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("UEAssist"));
    const FText Title = FText::Format(LOCTEXT("Title", "UE Assist {0}"), FText::FromString(Plugin.IsValid() ? Plugin->GetDescriptor().VersionName : FString()));
    StatusMessage = TEXT("Prêt. Local par défaut ; aucune requête en ligne sans autorisation du projet.");

    auto LocalOnly = [this]() { return IsLocalEngine() ? EVisibility::Visible : EVisibility::Collapsed; };
    auto LocalTextOnly = [this]() { return IsLocalEngine() && IsTextWork() ? EVisibility::Visible : EVisibility::Collapsed; };

    ChildSlot
    [
        SNew(SBorder)
        .Padding(10.0f)
        [
            SNew(SVerticalBox)

            + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 8)
            [
                SNew(SHorizontalBox)
                + SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
                [
                    SNew(STextBlock).Text(Title).Font(FAppStyle::GetFontStyle("HeadingExtraSmall"))
                ]
                + SHorizontalBox::Slot().AutoWidth().Padding(4, 0, 0, 0)
                [
                    MakeButton(LOCTEXT("Wizard", "Assistant"), LOCTEXT("WizardTip", "Détection du GPU, de llama-server et des modèles, profil conseillé, jeu de règles."), FOnClicked::CreateSP(this, &SUEAssistPanel::OnWizardClicked))
                ]
                + SHorizontalBox::Slot().AutoWidth().Padding(4, 0, 0, 0)
                [
                    MakeButton(LOCTEXT("Keys", "Clés API..."), LOCTEXT("KeysTip", "Enregistrer les clés des fournisseurs en ligne dans le coffre Windows (jamais dans le projet)."), FOnClicked::CreateSP(this, &SUEAssistPanel::OnKeysClicked))
                ]
                + SHorizontalBox::Slot().AutoWidth().Padding(4, 0, 0, 0)
                [
                    MakeButton(LOCTEXT("Settings", "Réglages"), LOCTEXT("SettingsTip", "Chemins, modèles, performance et fournisseurs (propres à ce PC)."), FOnClicked::CreateSP(this, &SUEAssistPanel::OnOpenSettings, FName(TEXT("UE Assist"))))
                ]
                + SHorizontalBox::Slot().AutoWidth().Padding(4, 0, 0, 0)
                [
                    MakeButton(LOCTEXT("Rules", "Règles du projet"), LOCTEXT("RulesTip", "Jeu de règles, racines autorisées, confirmations, accès en ligne, règles transmises à l'IA (partagées avec l'équipe)."), FOnClicked::CreateSP(this, &SUEAssistPanel::OnOpenSettings, FName(TEXT("UE Assist Rules"))))
                ]
                + SHorizontalBox::Slot().AutoWidth().Padding(4, 0, 0, 0)
                [
                    MakeButton(LOCTEXT("About", "?"), LOCTEXT("AboutTip", "À propos : version, licence, extensions chargées, UE Assist Pro."), FOnClicked::CreateSP(this, &SUEAssistPanel::OnAboutClicked))
                ]
            ]

            + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 6)
            [
                SNew(SHorizontalBox)
                + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 6, 0)
                [ MakeLabel(LOCTEXT("Engine", "Moteur")) ]
                + SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 14, 0)
                [
                    SNew(SBox).MinDesiredWidth(110.0f)
                    [ MakeCombo(&EngineOptions, &SelectedEngine, [this]() { RefreshStatusLines(); }) ]
                ]
                + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 6, 0)
                [ MakeLabel(LOCTEXT("WorkType", "Type")) ]
                + SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 14, 0)
                [
                    SNew(SBox).MinDesiredWidth(140.0f)
                    [
                        MakeCombo(&WorkOptions, &SelectedWork, [this]()
                        {
                            // Videos and 3D only come from online providers, images too unless local generation is set up:
                            // switch the engine instead of showing an error.
                            const EUEAssistWorkType Work = static_cast<EUEAssistWorkType>(SelectedWork->Value);
                            FString Why;
                            const bool bOnlineOnly = Work == EUEAssistWorkType::Video || Work == EUEAssistWorkType::Model3D
                                || (Work == EUEAssistWorkType::Image && !FLocalImageGenerator::CheckSetup(Why));
                            if (bOnlineOnly && IsLocalEngine() && EngineOptions.IsValidIndex(1))
                            {
                                SelectedEngine = EngineOptions[1];
                            }
                            RefreshStatusLines();
                        })
                    ]
                ]
                + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 6, 0)
                [
                    SNew(STextBlock).Text(LOCTEXT("Role", "Rôle")).Visibility_Lambda(LocalTextOnly)
                ]
                + SHorizontalBox::Slot().AutoWidth()
                [
                    SNew(SBox).MinDesiredWidth(140.0f).Visibility_Lambda(LocalTextOnly)
                    [ MakeCombo(&RouteOptions, &SelectedRoute, [this]() { RefreshStatusLines(); }) ]
                ]
            ]

            + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 6)
            [
                SNew(SHorizontalBox)
                .Visibility_Lambda(LocalOnly)
                + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 6, 0)
                [ MakeLabel(LOCTEXT("Model", "Modèle")) ]
                + SHorizontalBox::Slot().FillWidth(1.0f).Padding(0, 0, 4, 0)
                [
                    MakeCombo(&ModelOptions, &SelectedModel, [this]()
                    {
                        if (SelectedModel.IsValid() && !SelectedModel->Path.IsEmpty())
                        {
                            UUEAssistSettings* Settings = GetMutableDefault<UUEAssistSettings>();
                            Settings->MainModelPath.FilePath = SelectedModel->Path;
                            Settings->SaveConfig();
                            RefreshStatusLines();
                        }
                    }, &ModelCombo)
                ]
                + SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 4, 0)
                [
                    MakeButton(LOCTEXT("ImportModels", "Importer..."), LOCTEXT("ImportModelsTip", "Choisir un dossier : chaque modèle est reconnu par son contenu (texte, vision, image, VAE, encodeurs) et rangé avec ses composants."), FOnClicked::CreateSP(this, &SUEAssistPanel::OnImportModelsClicked))
                ]
                + SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 14, 0)
                [
                    MakeButton(LOCTEXT("BrowseModel", "Parcourir..."), LOCTEXT("BrowseModelTip", "Choisir un modèle .gguf n'importe où sur ce PC (disque interne, externe, autre dossier)."), FOnClicked::CreateSP(this, &SUEAssistPanel::OnBrowseModelClicked))
                ]
                + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 6, 0)
                [ MakeLabel(LOCTEXT("Profile", "Profil")) ]
                + SHorizontalBox::Slot().AutoWidth()
                [
                    SNew(SBox).MinDesiredWidth(110.0f)
                    [
                        MakeCombo(&ProfileOptions, &SelectedProfile, [this]()
                        {
                            UUEAssistSettings* Settings = GetMutableDefault<UUEAssistSettings>();
                            Settings->PerformanceProfile = static_cast<EUEAssistPerformanceProfile>(SelectedProfile->Value);
                            Settings->SaveConfig();
                            StatusMessage = TEXT("Profil enregistré : appliqué au prochain chargement du modèle.");
                        })
                    ]
                ]
            ]

            + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 4)
            [
                SNew(STextBlock)
                .Text_Lambda([this]() { return FText::FromString(RouteLine); })
                .ColorAndOpacity(FSlateColor::UseSubduedForeground())
                .AutoWrapText(true)
            ]

            + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 6)
            [
                SNew(SHorizontalBox)
                + SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 4, 0)
                [
                    SNew(SButton)
                    .Text(LOCTEXT("TaskTab", "Tâche"))
                    .OnClicked_Lambda([this]() { bShowHistory = false; return FReply::Handled(); })
                ]
                + SHorizontalBox::Slot().AutoWidth()
                [
                    SNew(SButton)
                    .Text_Lambda([this]() { return FText::Format(LOCTEXT("HistoryTab", "Historique ({0})"), FText::AsNumber(HistoryItems.Num())); })
                    .OnClicked_Lambda([this]() { bShowHistory = true; RefreshHistory(); return FReply::Handled(); })
                ]
                + SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center).Padding(10, 0, 0, 0)
                [
                    SNew(STextBlock)
                    .Text_Lambda([this]() { return FText::FromString(StepLine); })
                    .ColorAndOpacity(FSlateColor::UseSubduedForeground())
                ]
            ]

            // Above both views: the agent's question stays in sight from the history too.
            + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 6)
            [
                BuildConfirmBox()
            ]

            + SVerticalBox::Slot().FillHeight(1.0f)
            [
                SNew(SWidgetSwitcher)
                .WidgetIndex_Lambda([this]() { return bShowHistory ? 1 : 0; })
                + SWidgetSwitcher::Slot()[ BuildTaskView() ]
                + SWidgetSwitcher::Slot()[ BuildHistoryView() ]
            ]
        ]
    ];

    if (Orchestrator.IsValid())
    {
        ChunkHandle = Orchestrator->OnTaskChunk.AddSP(this, &SUEAssistPanel::OnTaskChunk);
        StatusHandle = Orchestrator->OnTaskStatus.AddSP(this, &SUEAssistPanel::OnTaskStatus);
        FinishedHandle = Orchestrator->OnTaskFinished.AddSP(this, &SUEAssistPanel::OnTaskFinished);
        QueueHandle = Orchestrator->OnQueueChanged.AddSP(this, &SUEAssistPanel::OnQueueChanged);

        // Reopening the panel shows the running task or the last proposal waiting for a decision.
        FString Focus = Orchestrator->GetCurrentTaskId();
        if (Focus.IsEmpty())
        {
            const TArray<FString> Pending = Orchestrator->GetStore().FindIdsWithStatus(EUEAssistTaskStatus::AwaitingApproval);
            Focus = Pending.Num() > 0 ? Pending.Last() : FString();
        }
        if (!Focus.IsEmpty())
        {
            ShowTask(Focus);
        }
    }
    RefreshHistory();
    RefreshStatusLines();
    RegisterActiveTimer(0.1f, FWidgetActiveTimerDelegate::CreateSP(this, &SUEAssistPanel::OnTimer));
}

TSharedRef<SWidget> SUEAssistPanel::BuildConfirmBox()
{
    // The agent waits for the user: its whole request, answered here (no modal dialog, the editor stays usable). The
    // buttons wake up a moment after a request appears, so a click meant for the previous one cannot approve it.
    auto CanAnswer = [this]() { return PendingConfirm.IsSet() && FPlatformTime::Seconds() - PendingShownAt >= 0.5; };
    return SNew(SBorder)
        .Visibility_Lambda([this]() { return PendingConfirm.IsSet() ? EVisibility::Visible : EVisibility::Collapsed; })
        .BorderImage(FAppStyle::GetBrush("ToolPanel.GroupBorder"))
        .BorderBackgroundColor(FLinearColor(1.0f, 0.75f, 0.3f))
        .Padding(8.0f)
        [
            SNew(SVerticalBox)
            + SVerticalBox::Slot().AutoHeight()
            [
                SNew(STextBlock)
                .Text_Lambda([this]()
                {
                    return FText::FromString(!PendingConfirm.IsSet() ? FString() : FString::Printf(TEXT("À confirmer (%s) : %s"), *Orchestrator->GetCurrentTaskId(), *PendingConfirm->Title));
                })
                .Font(FAppStyle::GetFontStyle("SmallFontBold"))
                .AutoWrapText(true)
            ]
            + SVerticalBox::Slot().AutoHeight()
            [
                SNew(STextBlock)
                .Text_Lambda([this]() { return FText::FromString(PendingConfirm.IsSet() && !PendingConfirm->Level.IsEmpty() ? TEXT("Niveau : ") + PendingConfirm->Level : FString()); })
                .ColorAndOpacity(FSlateColor::UseSubduedForeground())
            ]
            + SVerticalBox::Slot().AutoHeight().Padding(0, 4)
            [
                SNew(SBox).MaxDesiredHeight(220.0f)
                [
                    SNew(SScrollBox)
                    + SScrollBox::Slot()
                    [
                        SNew(STextBlock)
                        .Text_Lambda([this]() { return FText::FromString(PendingConfirm.IsSet() ? PendingConfirm->Message : FString()); })
                        .AutoWrapText(true)
                    ]
                ]
            ]
            + SVerticalBox::Slot().AutoHeight()
            [
                SNew(SHorizontalBox)
                + SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
                [
                    MakeButton(LOCTEXT("ConfirmYes", "Appliquer"), LOCTEXT("ConfirmYesTip", "Fait exactement ce qui est décrit. Annulable avec Ctrl+Z, sauf les commandes console et les sauvegardes."),
                        FOnClicked::CreateSP(this, &SUEAssistPanel::OnConfirmAnswered, true), TAttribute<bool>::CreateLambda(CanAnswer))
                ]
                + SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
                [
                    MakeButton(LOCTEXT("ConfirmNo", "Refuser"), LOCTEXT("ConfirmNoTip", "Rien n'est fait ; l'agent en est informé et continue autrement."),
                        FOnClicked::CreateSP(this, &SUEAssistPanel::OnConfirmAnswered, false), TAttribute<bool>::CreateLambda(CanAnswer))
                ]
                + SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
                [
                    SNew(STextBlock).Text(LOCTEXT("ConfirmHint", "ANNULER arrête la tâche.")).ColorAndOpacity(FSlateColor::UseSubduedForeground())
                ]
            ]
        ];
}

TSharedRef<SWidget> SUEAssistPanel::BuildTaskView()
{
    auto NotBusyOrQueue = [this]() { return Orchestrator.IsValid(); };
    return SNew(SVerticalBox)
        + SVerticalBox::Slot().FillHeight(0.35f).Padding(0, 0, 0, 6)
        [
            SAssignNew(PromptBox, SMultiLineEditableTextBox)
            .HintText(LOCTEXT("Hint", "Ex. : Place 30 rochers autour du centre, un sol de 50 m et un éclairage de coucher de soleil. En Texte / Code, la conversation continue d'un message à l'autre."))
            .AutoWrapText(true)
        ]

        + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 6)
        [
            SNew(SHorizontalBox)
            + SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
            [
                MakeButton(LOCTEXT("Attach", "Joindre..."), LOCTEXT("AttachTip", "Joindre des références au prochain message : images (lues par les modèles vision), PDF (en ligne), documents texte et code."),
                    FOnClicked::CreateSP(this, &SUEAssistPanel::OnAttachClicked))
            ]
            + SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
            [
                SNew(SBox).Visibility_Lambda([this]() { return PendingAttachments.Num() > 0 ? EVisibility::Visible : EVisibility::Collapsed; })
                [
                    MakeButton(LOCTEXT("ClearAttach", "Retirer"), LOCTEXT("ClearAttachTip", "Retire les pièces jointes du prochain message."),
                        FOnClicked::CreateSP(this, &SUEAssistPanel::OnClearAttachmentsClicked))
                ]
            ]
            + SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
            [
                SNew(STextBlock)
                .Text_Lambda([this]() { return FText::FromString(DescribeAttachments()); })
                .ColorAndOpacity(FSlateColor::UseSubduedForeground())
                .AutoWrapText(true)
            ]
            + SHorizontalBox::Slot().AutoWidth().Padding(6, 0, 0, 0)
            [
                SNew(SBox).Visibility_Lambda([this]() { return IsChatWork() ? EVisibility::Visible : EVisibility::Collapsed; })
                [
                    MakeButton(LOCTEXT("NewChat", "Nouvelle conversation"), LOCTEXT("NewChatTip", "Repart de zéro : le modèle oublie les échanges précédents (ils restent dans l'Historique)."),
                        FOnClicked::CreateSP(this, &SUEAssistPanel::OnNewConversationClicked))
                ]
            ]
        ]

        + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 6)
        [
            SNew(SHorizontalBox)
            + SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
            [
                SNew(SButton)
                .Text_Lambda([this]() { return IsBusy() ? LOCTEXT("Queue", "AJOUTER À LA FILE") : LOCTEXT("Run", "LANCER"); })
                .ToolTipText(LOCTEXT("RunTip", "Texte/Code : réponse. Actions, Python, C++ : proposition à vérifier puis APPLIQUER. Image/Vidéo/3D : génération puis import. Si une tâche tourne déjà, la demande attend son tour."))
                .IsEnabled_Lambda(NotBusyOrQueue)
                .OnClicked(this, &SUEAssistPanel::OnRunClicked)
            ]
            + SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
            [
                SNew(SBox).Visibility_Lambda([this]() { return IsTextWork() ? EVisibility::Visible : EVisibility::Collapsed; })
                [
                    MakeButton(LOCTEXT("Plan", "PLAN SEUL"), LOCTEXT("PlanTip", "Plan, invariants et tests d'acceptation, sans implémentation."),
                        FOnClicked::CreateSP(this, &SUEAssistPanel::OnPlanClicked), TAttribute<bool>::CreateLambda(NotBusyOrQueue))
                ]
            ]
            + SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
            [
                MakeButton(LOCTEXT("Apply", "APPLIQUER"), LOCTEXT("ApplyTip", "Applique la proposition affichée : plan (une transaction annulable), script Python (transaction annulable) ou code C++ (copie de sauvegarde, puis compilation)."),
                    FOnClicked::CreateSP(this, &SUEAssistPanel::OnApplyClicked), TAttribute<bool>::CreateLambda([this]() { return FocusAwaitsApproval(); }))
            ]
            + SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
            [
                MakeButton(LOCTEXT("Reject", "REJETER"), LOCTEXT("RejectTip", "Abandonne la proposition affichée."),
                    FOnClicked::CreateSP(this, &SUEAssistPanel::OnRejectClicked), TAttribute<bool>::CreateLambda([this]() { return FocusAwaitsApproval(); }))
            ]
            + SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
            [
                MakeButton(LOCTEXT("Cancel", "ANNULER"), LOCTEXT("CancelTip", "Arrête la tâche en cours (les tâches en file restent en file)."),
                    FOnClicked::CreateSP(this, &SUEAssistPanel::OnCancelClicked), TAttribute<bool>::CreateLambda([this]() { return IsBusy(); }))
            ]
            + SHorizontalBox::Slot().AutoWidth()
            [
                SNew(SButton)
                .Text_Lambda([this]() { return Orchestrator.IsValid() && Orchestrator->IsPausedByUser() ? LOCTEXT("Resume", "REPRENDRE") : LOCTEXT("Pause", "PAUSE"); })
                .ToolTipText(LOCTEXT("PauseTip", "PAUSE : la tâche en cours se termine, les tâches en file attendent. REPRENDRE : la file repart."))
                .OnClicked(this, &SUEAssistPanel::OnPauseClicked)
            ]
            + SHorizontalBox::Slot().AutoWidth().Padding(6, 0, 0, 0)
            [
                // Only when the shown task left level changes that can still be undone together.
                SNew(SBox).Visibility_Lambda([this]() { return FocusUndoable > 0 ? EVisibility::Visible : EVisibility::Collapsed; })
                [
                    SNew(SButton)
                    .Text_Lambda([this]() { return FText::Format(LOCTEXT("UndoTask", "DÉFAIRE LA TÂCHE ({0})"), FocusUndoable); })
                    .ToolTipText(LOCTEXT("UndoTaskTip", "Défait en une fois les modifications du niveau faites par cette tâche (étapes de l'agent, plan ou script appliqué), tant qu'elles sont les plus récentes. Ctrl+Y les refait une à une."))
                    .OnClicked(this, &SUEAssistPanel::OnUndoTaskClicked)
                ]
            ]
        ]

        + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 2)
        [
            SNew(STextBlock).Text_Lambda([this]() { return FText::FromString(StatusMessage); }).AutoWrapText(true)
        ]
        + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 2)
        [
            SNew(STextBlock)
            .Text_Lambda([this]() { return FText::FromString(ResourcesLine); })
            .ColorAndOpacity(FSlateColor::UseSubduedForeground())
            .AutoWrapText(true)
        ]
        + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 6)
        [
            SNew(STextBlock)
            .Text_Lambda([this]() { return FText::FromString(AdviceLine); })
            .Visibility_Lambda([this]() { return AdviceLine.IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })
            .ColorAndOpacity(FLinearColor(1.0f, 0.75f, 0.3f))
            .AutoWrapText(true)
        ]

        + SVerticalBox::Slot().FillHeight(0.65f)
        [
            SAssignNew(OutputBox, SMultiLineEditableTextBox)
            .IsReadOnly(true)
            .AutoWrapText(true)
        ]

        + SVerticalBox::Slot().AutoHeight().Padding(0, 8, 0, 0)
        [
            SNew(SWrapBox)
            .UseAllottedSize(true)
            + SWrapBox::Slot().Padding(0, 0, 6, 4)
            [
                MakeButton(LOCTEXT("Sandbox", "Niveau bac à sable"), LOCTEXT("SandboxTip", "Crée et ouvre un niveau vide dans la racine autorisée (Maps/AI_Sandbox_<date>)."),
                    FOnClicked::CreateSP(this, &SUEAssistPanel::OnSandboxLevelClicked))
            ]
            + SWrapBox::Slot().Padding(0, 0, 6, 4)
            [
                MakeButton(LOCTEXT("Smoke", "Smoke test"), LOCTEXT("SmokeTip", "10 cubes, une lumière et un brouillard dans le niveau sandbox courant."),
                    FOnClicked::CreateSP(this, &SUEAssistPanel::OnSmokeTestClicked))
            ]
            + SWrapBox::Slot().Padding(0, 0, 6, 4)
            [
                MakeButton(LOCTEXT("Clear", "Nettoyer le sandbox"), LOCTEXT("ClearTip", "Supprime les acteurs créés par UE Assist dans le niveau courant (confirmation obligatoire)."),
                    FOnClicked::CreateSP(this, &SUEAssistPanel::OnClearSandboxClicked))
            ]
            + SWrapBox::Slot().Padding(0, 0, 6, 4)
            [
                MakeButton(LOCTEXT("CompileBP", "Compiler les Blueprints"), LOCTEXT("CompileBPTip", "Compile les Blueprints du projet et liste ceux en erreur."),
                    FOnClicked::CreateSP(this, &SUEAssistPanel::OnCompileBlueprintsClicked))
            ]

            + SWrapBox::Slot().Padding(0, 0, 6, 4)
            [
                MakeButton(LOCTEXT("Memory", "Mémoire projet"), LOCTEXT("MemoryTip", "Crée (si besoin) et ouvre <Projet>/UE_ASSIST : canon, décisions, fournisseurs, provenance."),
                    FOnClicked::CreateSP(this, &SUEAssistPanel::OnProjectMemoryClicked))
            ]
            + SWrapBox::Slot().Padding(0, 0, 6, 4)
            [
                MakeButton(LOCTEXT("Logs", "Journaux"), LOCTEXT("LogsTip", "Ouvre Saved/UE_ASSIST/logs (journal des tâches et de llama-server)."),
                    FOnClicked::CreateSP(this, &SUEAssistPanel::OnOpenLogsClicked))
            ]
        ];
}

TSharedRef<SWidget> SUEAssistPanel::BuildHistoryView()
{
    return SNew(SVerticalBox)
        + SVerticalBox::Slot().FillHeight(1.0f).Padding(0, 0, 0, 6)
        [
            SAssignNew(HistoryList, SListView<FUEAssistHistoryRowPtr>)
            .ListItemsSource(&HistoryItems)
            .OnGenerateRow(this, &SUEAssistPanel::MakeHistoryRow)
            .SelectionMode(ESelectionMode::None)
        ]
        + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 4)
        [
            SNew(STextBlock).Text(LOCTEXT("Capabilities", "Taux de réussite mesurés (moteur Auto) :")).Font(FAppStyle::GetFontStyle("SmallFontBold"))
        ]
        + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 6)
        [
            SNew(STextBlock)
            .Text_Lambda([this]() { return FText::FromString(CapabilityLine); })
            .ColorAndOpacity(FSlateColor::UseSubduedForeground())
            .AutoWrapText(true)
        ]
        + SVerticalBox::Slot().AutoHeight()
        [
            SNew(SHorizontalBox)
            + SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
            [
                MakeButton(LOCTEXT("Report", "Rapport des assets IA"), LOCTEXT("ReportTip", "Exporte la liste des assets générés (source, modèle, licence, prompt) dans UE_ASSIST/reports."),
                    FOnClicked::CreateSP(this, &SUEAssistPanel::OnAssetsReportClicked))
            ]
        ];
}

TSharedRef<ITableRow> SUEAssistPanel::MakeHistoryRow(FUEAssistHistoryRowPtr Item, const TSharedRef<STableViewBase>& Owner)
{
    const FString TaskId = Item.IsValid() ? *Item : FString();
    const FUEAssistTaskRecord* Record = Orchestrator.IsValid() ? Orchestrator->GetStore().Find(TaskId) : nullptr;
    if (!Record)
    {
        return SNew(STableRow<FUEAssistHistoryRowPtr>, Owner)[ SNew(STextBlock).Text(FText::FromString(TaskId)) ];
    }

    const EUEAssistTaskStatus Status = Record->Status;
    const bool bCode = Record->WorkType == EUEAssistWorkType::CppCode;
    const FString Summary = FString::Printf(TEXT("%s  [%s]  %s / %s  %s%s\n%s"),
        *Record->Id, FUEAssistTaskStore::StatusLabel(Status), WorkLabel(Record->WorkType), LexToString(Record->Engine),
        Record->Attempts > 0 ? *FString::Printf(TEXT("tentatives %d  "), Record->Attempts) : TEXT(""),
        *(Record->Updated + (FDateTime::Now() - FDateTime::UtcNow())).ToString(TEXT("%d/%m %H:%M")), *Record->Prompt.Left(160).Replace(TEXT("\n"), TEXT(" ")));

    TSharedRef<SHorizontalBox> Actions = SNew(SHorizontalBox);
    auto AddAction = [&Actions](const FText& Label, const FText& Tip, TFunction<void()> Action)
    {
        Actions->AddSlot().AutoWidth().Padding(2, 0)
        [
            SNew(SButton).Text(Label).ToolTipText(Tip).OnClicked_Lambda([Action]() { Action(); return FReply::Handled(); })
        ];
    };
    TWeakPtr<SUEAssistPanel> WeakThis = SharedThis(this);
    AddAction(LOCTEXT("Show", "Voir"), LOCTEXT("ShowTip", "Affiche la demande, le résultat et la proposition dans l'onglet Tâche."), [WeakThis, TaskId]()
    {
        if (const TSharedPtr<SUEAssistPanel> Self = WeakThis.Pin())
        {
            Self->ShowTask(TaskId);
            Self->bShowHistory = false;
        }
    });
    if (Status == EUEAssistTaskStatus::Queued)
    {
        AddAction(LOCTEXT("Dequeue", "Retirer"), LOCTEXT("DequeueTip", "Retire la tâche de la file."), [WeakThis, TaskId]()
        {
            if (const TSharedPtr<SUEAssistPanel> Self = WeakThis.Pin())
            {
                Self->Orchestrator->CancelQueued(TaskId);
            }
        });
    }
    if (Record->IsFinished())
    {
        AddAction(LOCTEXT("Relaunch", "Relancer"), LOCTEXT("RelaunchTip", "Remet la même demande dans la file."), [WeakThis, TaskId]()
        {
            if (const TSharedPtr<SUEAssistPanel> Self = WeakThis.Pin())
            {
                Self->FocusTaskId = Self->Orchestrator->Relaunch(TaskId);
                Self->ClearOutput();
            }
        });
        if (FUEAssistOnlineSession::IsAllowedByProject() && Record->Engine != EUEAssistEngine::Online)
        {
            AddAction(LOCTEXT("RelaunchOnline", "En ligne"), LOCTEXT("RelaunchOnlineTip", "Relance la demande avec le moteur en ligne (escalade)."), [WeakThis, TaskId]()
            {
                if (const TSharedPtr<SUEAssistPanel> Self = WeakThis.Pin())
                {
                    Self->FocusTaskId = Self->Orchestrator->Relaunch(TaskId, EUEAssistEngine::Online);
                    Self->ClearOutput();
                }
            });
        }
    }
    if (Orchestrator->CountUndoableChanges(TaskId) > 0)
    {
        AddAction(LOCTEXT("UndoTaskRow", "Défaire"), LOCTEXT("UndoTaskRowTip", "Défait en une fois les modifications du niveau faites par cette tâche, tant qu'elles sont les plus récentes. Ctrl+Y les refait une à une."), [WeakThis, TaskId]()
        {
            if (const TSharedPtr<SUEAssistPanel> Self = WeakThis.Pin())
            {
                Self->StatusMessage = Self->Orchestrator->UndoTask(TaskId).Message;
            }
        });
    }
    if (bCode && UEAssist::Files::HasBackup(UEAssist::Files::DefaultBackupRoot(), TaskId))
    {
        AddAction(LOCTEXT("Restore", "Restaurer"), LOCTEXT("RestoreTip", "Remet les fichiers de code comme avant la tâche (copie de sauvegarde)."), [WeakThis, TaskId]()
        {
            if (const TSharedPtr<SUEAssistPanel> Self = WeakThis.Pin())
            {
                const FUEAssistToolResult Result = Self->Orchestrator->RestoreFiles(TaskId);
                Self->StatusMessage = Result.Message;
            }
        });
    }

    const FLinearColor Color = Status == EUEAssistTaskStatus::Done ? FLinearColor(0.6f, 0.9f, 0.6f)
        : (Status == EUEAssistTaskStatus::AwaitingApproval || Status == EUEAssistTaskStatus::NeedsUserDecision ? FLinearColor(1.0f, 0.75f, 0.3f)
        : (Status == EUEAssistTaskStatus::Failed ? FLinearColor(1.0f, 0.5f, 0.5f) : FLinearColor(0.85f, 0.85f, 0.85f)));

    return SNew(STableRow<FUEAssistHistoryRowPtr>, Owner)
        .Padding(FMargin(2.0f, 3.0f))
        [
            SNew(SHorizontalBox)
            + SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
            [
                SNew(STextBlock).Text(FText::FromString(Summary)).ColorAndOpacity(Color).AutoWrapText(true)
            ]
            + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
            [
                Actions
            ]
        ];
}

TSharedRef<SWidget> SUEAssistPanel::MakeCombo(TArray<FUEAssistPanelOptionPtr>* Options, FUEAssistPanelOptionPtr* Selected, TFunction<void()> OnChanged, TSharedPtr<SComboBox<FUEAssistPanelOptionPtr>>* OutCombo)
{
    const bool bIsModelCombo = OutCombo != nullptr;
    TSharedRef<SComboBox<FUEAssistPanelOptionPtr>> Combo = SNew(SComboBox<FUEAssistPanelOptionPtr>)
        .OptionsSource(Options)
        .InitiallySelectedItem(*Selected)
        .OnComboBoxOpening_Lambda([this, bIsModelCombo]()
        {
            if (bIsModelCombo)
            {
                RefreshModelOptions();
                if (ModelCombo.IsValid())
                {
                    ModelCombo->RefreshOptions();
                }
            }
        })
        .OnGenerateWidget_Lambda([](FUEAssistPanelOptionPtr Item)
        {
            return SNew(STextBlock).Text(Item.IsValid() ? Item->Label : FText::GetEmpty());
        })
        .OnSelectionChanged_Lambda([Selected, OnChanged](FUEAssistPanelOptionPtr Item, ESelectInfo::Type SelectInfo)
        {
            if (Item.IsValid() && SelectInfo != ESelectInfo::Direct)
            {
                *Selected = Item;
                if (OnChanged)
                {
                    OnChanged();
                }
            }
        })
        [
            SNew(STextBlock).Text_Lambda([Selected]()
            {
                return Selected->IsValid() ? (*Selected)->Label : LOCTEXT("Choose", "Choisir...");
            })
        ];

    if (OutCombo)
    {
        *OutCombo = Combo;
    }
    return Combo;
}

TSharedRef<SWidget> SUEAssistPanel::MakeButton(const FText& Label, const FText& ToolTip, FOnClicked OnClicked, TAttribute<bool> IsEnabled)
{
    return SNew(SButton)
        .Text(Label)
        .ToolTipText(ToolTip)
        .OnClicked(OnClicked)
        .IsEnabled(IsEnabled);
}

void SUEAssistPanel::BuildOptions()
{
    EngineOptions = {
        MakeOption(LOCTEXT("EngineLocal", "Local"), static_cast<int32>(EUEAssistEngine::Local)),
        MakeOption(LOCTEXT("EngineOnline", "En ligne"), static_cast<int32>(EUEAssistEngine::Online))
    };
    if (GetDefault<UUEAssistSettings>()->bCapabilityRouting)
    {
        EngineOptions.Add(MakeOption(LOCTEXT("EngineAuto", "Auto (scores)"), static_cast<int32>(EUEAssistEngine::Auto)));
    }
    WorkOptions = {
        MakeOption(LOCTEXT("WorkText", "Texte / Code"), static_cast<int32>(EUEAssistWorkType::TextCode)),
        MakeOption(LOCTEXT("WorkAgent", "Agent (outils)"), static_cast<int32>(EUEAssistWorkType::Agent)),
        MakeOption(LOCTEXT("WorkActions", "Actions Unreal"), static_cast<int32>(EUEAssistWorkType::UnrealActions)),
        MakeOption(LOCTEXT("WorkPython", "Script Python"), static_cast<int32>(EUEAssistWorkType::PythonScript)),
        MakeOption(LOCTEXT("WorkCpp", "Code C++"), static_cast<int32>(EUEAssistWorkType::CppCode)),
        MakeOption(LOCTEXT("WorkImage", "Image"), static_cast<int32>(EUEAssistWorkType::Image)),
        MakeOption(LOCTEXT("WorkVideo", "Vidéo"), static_cast<int32>(EUEAssistWorkType::Video)),
        MakeOption(LOCTEXT("Work3D", "Modèle 3D"), static_cast<int32>(EUEAssistWorkType::Model3D))
    };
    RouteOptions = {
        MakeOption(LOCTEXT("RouteAuto", "Auto"), static_cast<int32>(EUEAssistRoute::Auto)),
        MakeOption(LOCTEXT("RouteDirector", "Planificateur"), static_cast<int32>(EUEAssistRoute::Director)),
        MakeOption(LOCTEXT("RouteCoder", "Codeur"), static_cast<int32>(EUEAssistRoute::Coder)),
        MakeOption(LOCTEXT("RouteTeam", "Équipe locale"), static_cast<int32>(EUEAssistRoute::LocalTeam))
    };
    ProfileOptions = {
        MakeOption(LOCTEXT("ProfileFast", "Rapide"), static_cast<int32>(EUEAssistPerformanceProfile::Fast)),
        MakeOption(LOCTEXT("ProfileBalanced", "Équilibré"), static_cast<int32>(EUEAssistPerformanceProfile::Balanced)),
        MakeOption(LOCTEXT("ProfileQuality", "Qualité"), static_cast<int32>(EUEAssistPerformanceProfile::Quality))
    };

    SelectedEngine = EngineOptions[0];
    SelectedWork = WorkOptions[0];
    SelectedRoute = RouteOptions[0];
    const int32 ProfileIndex = static_cast<int32>(GetDefault<UUEAssistSettings>()->PerformanceProfile);
    SelectedProfile = ProfileOptions.IsValidIndex(ProfileIndex) ? ProfileOptions[ProfileIndex] : ProfileOptions[1];
    RefreshModelOptions();
}

void SUEAssistPanel::RefreshModelOptions()
{
    const UUEAssistSettings* Settings = GetDefault<UUEAssistSettings>();
    const FString Current = FPaths::ConvertRelativePathToFull(Settings->GetMainModel());

    TArray<FString> Files;
    if (!Settings->ModelsRootPath.Path.IsEmpty())
    {
        IFileManager::Get().FindFilesRecursive(Files, *Settings->ModelsRootPath.Path, TEXT("*.gguf"), true, false);
    }
    // Models picked anywhere with "Parcourir..." (skipped while their drive is not there).
    for (const FString& Recent : Settings->RecentModelPaths)
    {
        if (FPaths::FileExists(Recent)
            && !Files.ContainsByPredicate([&Recent](const FString& File) { return FPaths::ConvertRelativePathToFull(File).Equals(Recent, ESearchCase::IgnoreCase); }))
        {
            Files.Add(Recent);
        }
    }
    if (!Settings->GetMainModel().IsEmpty() && FPaths::FileExists(Current)
        && !Files.ContainsByPredicate([&Current](const FString& File) { return FPaths::ConvertRelativePathToFull(File).Equals(Current, ESearchCase::IgnoreCase); }))
    {
        Files.Insert(Current, 0);
    }

    ModelOptions.Reset();
    SelectedModel.Reset();
    for (const FString& File : Files)
    {
        const FString Name = FPaths::GetCleanFilename(File);
        // Vision projectors are companion files, not chat models.
        if (Name.Contains(TEXT("mmproj"), ESearchCase::IgnoreCase))
        {
            continue;
        }
        FUEAssistPanelOptionPtr Option = MakeShared<FUEAssistPanelOption>();
        Option->Path = FPaths::ConvertRelativePathToFull(File);
        const bool bVision = !UEAssist::LlamaBuilds::FindProjector(Option->Path, FString()).IsEmpty();
        Option->Label = FText::FromString(FString::Printf(TEXT("%s (%.1f Go)%s"), *Name, IFileManager::Get().FileSize(*File) / (1024.0 * 1024.0 * 1024.0), bVision ? TEXT(" [vision]") : TEXT("")));
        if (Option->Path.Equals(Current, ESearchCase::IgnoreCase))
        {
            SelectedModel = Option;
        }
        ModelOptions.Add(Option);
    }

    if (ModelOptions.IsEmpty())
    {
        FUEAssistPanelOptionPtr Placeholder = MakeOption(LOCTEXT("NoModel", "Aucun modèle : Parcourir... pour choisir un fichier .gguf"), 0);
        ModelOptions.Add(Placeholder);
        SelectedModel = Placeholder;
    }
}

bool SUEAssistPanel::IsLocalEngine() const
{
    return !SelectedEngine.IsValid() || SelectedEngine->Value == static_cast<int32>(EUEAssistEngine::Local);
}

bool SUEAssistPanel::IsTextWork() const
{
    return !SelectedWork.IsValid() || SelectedWork->Value == static_cast<int32>(EUEAssistWorkType::TextCode);
}

bool SUEAssistPanel::IsChatWork() const
{
    return IsTextWork() || (SelectedWork.IsValid() && SelectedWork->Value == static_cast<int32>(EUEAssistWorkType::Agent));
}

bool SUEAssistPanel::IsBusy() const
{
    return Orchestrator.IsValid() && Orchestrator->IsBusy();
}

bool SUEAssistPanel::FocusAwaitsApproval() const
{
    if (!Orchestrator.IsValid() || FocusTaskId.IsEmpty())
    {
        return false;
    }
    const FUEAssistTaskRecord* Record = Orchestrator->GetStore().Find(FocusTaskId);
    return Record && Record->Status == EUEAssistTaskStatus::AwaitingApproval;
}

FUEAssistTaskSpec SUEAssistPanel::MakeSpec(bool bPlanOnly) const
{
    FUEAssistTaskSpec Spec;
    Spec.Prompt = PromptBox.IsValid() ? PromptBox->GetText().ToString().TrimStartAndEnd() : FString();
    Spec.Engine = SelectedEngine.IsValid() ? static_cast<EUEAssistEngine>(SelectedEngine->Value) : EUEAssistEngine::Local;
    Spec.WorkType = SelectedWork.IsValid() ? static_cast<EUEAssistWorkType>(SelectedWork->Value) : EUEAssistWorkType::TextCode;
    Spec.Route = SelectedRoute.IsValid() ? static_cast<EUEAssistRoute>(SelectedRoute->Value) : EUEAssistRoute::Auto;
    Spec.bPlanOnly = bPlanOnly;
    Spec.Attachments = PendingAttachments;
    if ((Spec.WorkType == EUEAssistWorkType::TextCode || Spec.WorkType == EUEAssistWorkType::Agent) && !bPlanOnly)
    {
        Spec.ConversationId = ConversationId;
    }
    return Spec;
}

FReply SUEAssistPanel::OnRunClicked()
{
    RunPrompt(false);
    return FReply::Handled();
}

FReply SUEAssistPanel::OnPlanClicked()
{
    RunPrompt(true);
    return FReply::Handled();
}

void SUEAssistPanel::RunPrompt(bool bPlanOnly)
{
    if (!Orchestrator.IsValid())
    {
        return;
    }
    FUEAssistTaskSpec Spec = MakeSpec(bPlanOnly);
    if (Spec.Prompt.IsEmpty())
    {
        StatusMessage = TEXT("Écris d'abord une tâche.");
        return;
    }
    // Texte / Code is a chat: each message continues the current conversation.
    const bool bChat = (Spec.WorkType == EUEAssistWorkType::TextCode || Spec.WorkType == EUEAssistWorkType::Agent) && !bPlanOnly;
    const bool bContinues = bChat && !ConversationId.IsEmpty() && Orchestrator->GetConversationTasks(ConversationId).Num() > 0;
    if (bChat && ConversationId.IsEmpty())
    {
        ConversationId = FGuid::NewGuid().ToString(EGuidFormats::Digits);
        Spec.ConversationId = ConversationId;
    }
    // The output shows this conversation already unless another task (plan, script...) was displayed meanwhile.
    const FUEAssistTaskRecord* Shown = Orchestrator->GetStore().Find(FocusTaskId);
    const bool bConversationShown = bContinues && Shown && Shown->ConversationId == ConversationId;
    const bool bQueued = IsBusy() || Orchestrator->IsQueuePaused();
    const FString TaskId = Orchestrator->Submit(Spec);
    FocusTaskId = TaskId;
    if (bContinues && !bConversationShown)
    {
        // Redraw the whole conversation, the new message included.
        ShowConversation(ConversationId, TaskId);
    }
    else
    {
        if (bContinues)
        {
            AppendOutput(TEXT("\n\n────────────────────────────────\n"));
        }
        else
        {
            ClearOutput();
        }
        AppendOutput(FString::Printf(TEXT("[Toi] (%s) %s\n"), *TaskId, *Spec.Prompt.Left(4000)));
        if (Spec.Attachments.Num() > 0)
        {
            AppendOutput(TEXT("[Pièces jointes] ") + UEAssist::Attachments::Describe(Spec.Attachments) + TEXT("\n"));
        }
        AppendOutput(bChat ? TEXT("\n[IA]\n") : TEXT("\n"));
    }
    PendingAttachments.Reset();
    if (PromptBox.IsValid() && bChat)
    {
        PromptBox->SetText(FText::GetEmpty());
    }
    FString Paused;
    Orchestrator->IsQueuePaused(&Paused);
    StatusMessage = bQueued ? FString::Printf(TEXT("%s ajoutée à la file. %s"), *TaskId, *Paused) : TEXT("En cours...");
    RefreshHistory();
}

void SUEAssistPanel::ShowTask(const FString& TaskId)
{
    if (!Orchestrator.IsValid())
    {
        return;
    }
    const FUEAssistTaskRecord* Record = Orchestrator->GetStore().Find(TaskId);
    if (!Record)
    {
        return;
    }
    FocusTaskId = TaskId;
    if (!Record->ConversationId.IsEmpty())
    {
        // Showing a chat task reopens its conversation: the next message continues it.
        ConversationId = Record->ConversationId;
        ShowConversation(Record->ConversationId, TaskId);
        return;
    }
    ClearOutput();
    AppendOutput(FString::Printf(TEXT("[%s] > %s\n\nÉtat : %s"), *Record->Id, *Record->Prompt.Left(2000), FUEAssistTaskStore::StatusLabel(Record->Status)));
    if (Record->Attempts > 0)
    {
        AppendOutput(FString::Printf(TEXT(" (tentatives : %d)"), Record->Attempts));
    }
    AppendOutput(TEXT("\n"));
    if (!Record->ResultSummary.IsEmpty())
    {
        AppendOutput(TEXT("\n[RÉSULTAT] ") + Record->ResultSummary + TEXT("\n"));
    }
    if (!Record->LastError.IsEmpty())
    {
        AppendOutput(TEXT("\n[DERNIÈRE ERREUR] ") + Record->LastError + TEXT("\n"));
    }
    if (Record->TouchedFiles.Num() > 0)
    {
        AppendOutput(TEXT("\n[FICHIERS] ") + FString::Join(Record->TouchedFiles, TEXT(", ")) + TEXT("\n"));
    }
    if (const TSharedPtr<FUEAssistProposal> Proposal = Orchestrator->GetProposal(TaskId))
    {
        AppendOutput(FString::Printf(TEXT("\n[PROPOSITION%s]\n%s\n"), Record->Status == EUEAssistTaskStatus::AwaitingApproval ? TEXT(" À VALIDER") : TEXT(""), *Proposal->Describe(ToolRegistry.Get())));
    }
    else if (Record->Proposal.IsValid())
    {
        FString Diff;
        if (Record->Proposal->TryGetStringField(TEXT("diff"), Diff) && !Diff.IsEmpty())
        {
            AppendOutput(TEXT("\n[DIFF APPLIQUÉ]\n") + Diff + TEXT("\n"));
        }
    }
    StatusMessage = FString::Printf(TEXT("%s : %s"), *Record->Id, FUEAssistTaskStore::StatusLabel(Record->Status));
}

void SUEAssistPanel::OnTaskChunk(const FString& TaskId, const FString& Text)
{
    if (TaskId != FocusTaskId)
    {
        // Follow the queue unless the user is looking at something that still needs a decision.
        const FUEAssistTaskRecord* Focus = Orchestrator->GetStore().Find(FocusTaskId);
        if (Focus && !Focus->IsFinished())
        {
            return;
        }
        ShowTask(TaskId);
    }
    AppendOutput(Text);
}

void SUEAssistPanel::OnTaskStatus(const FString& TaskId, const FString& Text)
{
    if (TaskId == FocusTaskId || FocusTaskId.IsEmpty())
    {
        StatusMessage = Text;
    }
    StepLine = FString::Printf(TEXT("%s : %s"), *TaskId, *Text);
}

void SUEAssistPanel::OnTaskFinished(const FUEAssistTaskResult& Result)
{
    RefreshHistory();
    if (Result.TaskId != FocusTaskId)
    {
        StatusMessage = FString::Printf(TEXT("%s : %s (onglet Historique)."), *Result.TaskId, FUEAssistTaskStore::StatusLabel(Result.Status));
        return;
    }
    HandleResult(Result);
}

void SUEAssistPanel::OnQueueChanged()
{
    RefreshHistory();
}

void SUEAssistPanel::HandleResult(const FUEAssistTaskResult& Result)
{
    const FUEAssistResponse& Response = Result.Response;
    if (!Result.Route.Reason.IsEmpty())
    {
        AppendOutput(TEXT("\n\n[ROUTE] ") + Result.Route.Reason + TEXT("\n"));
    }
    if (!Result.Route.Hint.IsEmpty())
    {
        AppendOutput(TEXT("[CONSEIL] ") + Result.Route.Hint + TEXT("\n"));
    }

    switch (Result.Status)
    {
    case EUEAssistTaskStatus::Cancelled:
        AppendOutput(TEXT("[ANNULÉ] ") + (Response.Error.IsEmpty() ? FString(TEXT("Annulé.")) : Response.Error) + TEXT("\n"));
        StatusMessage = TEXT("Annulé.");
        return;

    case EUEAssistTaskStatus::AwaitingApproval:
        if (Result.Proposal.IsValid())
        {
            AppendOutput(TEXT("\n[PROPOSITION À VALIDER]\n") + Result.Proposal->Describe(ToolRegistry.Get()) + TEXT("\n"));
        }
        StatusMessage = TEXT("Proposition prête : vérifie-la puis clique APPLIQUER (ou REJETER).");
        break;

    case EUEAssistTaskStatus::Queued:
        AppendOutput(TEXT("\n[ÉCHEC] ") + Response.Error + TEXT("\n[CORRECTION] ") + Response.Warning + TEXT("\n"));
        StatusMessage = Response.Warning;
        return;

    case EUEAssistTaskStatus::AwaitingBuild:
        AppendOutput(TEXT("\n[COMPILATION] ") + Response.Text + TEXT("\n"));
        StatusMessage = Response.Text;
        return;

    case EUEAssistTaskStatus::NeedsUserDecision:
        AppendOutput(TEXT("\n[DÉCISION REQUISE] ") + Response.Error + TEXT("\n"));
        StatusMessage = TEXT("Décision requise : voir la sortie et l'onglet Historique (Relancer, En ligne, Restaurer).");
        return;

    case EUEAssistTaskStatus::Failed:
        if (Result.Plan.IsValid() && ToolRegistry.IsValid())
        {
            AppendOutput(TEXT("[PLAN PROPOSÉ]\n") + ToolRegistry->DescribePlan(*Result.Plan) + TEXT("\n"));
        }
        if (!Result.PlanError.IsEmpty())
        {
            AppendOutput(TEXT("[REFUSÉ PAR LES RÈGLES] ") + Result.PlanError + TEXT("\nRéponse brute :\n") + Response.Text.Left(4000) + TEXT("\n"));
            StatusMessage = TEXT("Proposition refusée par la validation : rien n'a été appliqué.");
            return;
        }
        AppendOutput(TEXT("[ERREUR] ") + (Response.Error.IsEmpty() ? Response.Text : Response.Error) + TEXT("\n"));
        StatusMessage = TEXT("Échec : ") + (Response.Error.IsEmpty() ? Response.Text : Response.Error).Left(200);
        return;

    default:
        if (Result.bHasMedia)
        {
            AppendOutput(TEXT("[MÉDIA]\n") + Response.Text + TEXT("\n"));
            StatusMessage = Result.Import.bSuccess ? TEXT("Média généré et importé.")
                : (Result.Import.bCancelled ? TEXT("Média généré (import annulé).") : TEXT("Média généré, import incomplet (voir la sortie)."));
        }
        else if (Result.Proposal.IsValid() || Result.Plan.IsValid())
        {
            AppendOutput(TEXT("\n[RÉSULTAT] ") + Response.Text + TEXT("\n"));
            StatusMessage = TEXT("Terminé.");
        }
        else if (Response.Usage.InputTokens + Response.Usage.OutputTokens > 0 || !Response.Model.IsEmpty())
        {
            StatusMessage = FString::Printf(TEXT("Terminé en %.1f s (%s)."), Response.DurationSeconds, *Response.Model);
        }
        else
        {
            AppendOutput(TEXT("\n[RÉSULTAT] ") + Response.Text + TEXT("\n"));
            StatusMessage = TEXT("Terminé.");
        }
        break;
    }

    if (!Response.Warning.IsEmpty())
    {
        AppendOutput(TEXT("[AVERTISSEMENT] ") + Response.Warning + TEXT("\n"));
    }
    if (Response.Usage.InputTokens + Response.Usage.OutputTokens > 0)
    {
        StatusMessage += FString::Printf(TEXT(" | %lld + %lld tokens"), Response.Usage.InputTokens, Response.Usage.OutputTokens);
    }
    if (Response.Usage.CostUsd > 0.0)
    {
        StatusMessage += FString::Printf(TEXT(" | %.4f $"), Response.Usage.CostUsd);
    }
    if (Response.TokensPerSecond > 0.0)
    {
        StatusMessage += FString::Printf(TEXT(" | %.1f tok/s"), Response.TokensPerSecond);
    }
}

FReply SUEAssistPanel::OnApplyClicked()
{
    if (!Orchestrator.IsValid() || FocusTaskId.IsEmpty())
    {
        return FReply::Handled();
    }
    StatusMessage = TEXT("Application...");
    const FUEAssistToolResult Result = Orchestrator->ApplyProposal(FocusTaskId);
    AppendOutput(FString::Printf(TEXT("\n[UNREAL] %s\n"), *Result.Message));
    StatusMessage = Result.bCancelled ? TEXT("Application annulée.") : (Result.bSuccess ? TEXT("Appliqué.") : TEXT("Échec (voir la sortie)."));
    RefreshHistory();
    return FReply::Handled();
}

FReply SUEAssistPanel::OnRejectClicked()
{
    if (Orchestrator.IsValid() && Orchestrator->RejectProposal(FocusTaskId))
    {
        AppendOutput(TEXT("\n[REJETÉ] Proposition abandonnée.\n"));
        StatusMessage = TEXT("Proposition rejetée.");
    }
    return FReply::Handled();
}

void SUEAssistPanel::ApplyToolPlan(const FUEAssistActionPlan& Plan, const FString& Label)
{
    if (!ToolRegistry.IsValid())
    {
        return;
    }
    const FUEAssistToolResult Result = ToolRegistry->ApplyPlan(Plan);
    AppendOutput(FString::Printf(TEXT("\n[UNREAL] %s\n"), *Result.Message));
    StatusMessage = Result.bCancelled ? Label + TEXT(" : annulé.") : (Result.bSuccess ? Label + TEXT(" : fait.") : Label + TEXT(" : échec (voir la sortie)."));
}

FReply SUEAssistPanel::OnCancelClicked()
{
    if (IsBusy())
    {
        StatusMessage = TEXT("Annulation...");
        Orchestrator->Cancel();
    }
    return FReply::Handled();
}

FReply SUEAssistPanel::OnConfirmAnswered(bool bApprove)
{
    if (Orchestrator.IsValid() && PendingConfirm.IsSet())
    {
        // The answer names the request on screen; hidden at once (one answer per request), a new request shows up at
        // the next refresh.
        const FString Key = PendingConfirm->Key();
        PendingConfirm.Reset();
        Orchestrator->AnswerConfirmation(Key, bApprove);
    }
    return FReply::Handled();
}

FReply SUEAssistPanel::OnUndoTaskClicked()
{
    if (Orchestrator.IsValid() && !FocusTaskId.IsEmpty())
    {
        const FUEAssistToolResult Result = Orchestrator->UndoTask(FocusTaskId);
        AppendOutput(TEXT("\n[DÉFAIRE] ") + Result.Message + TEXT("\n"));
        StatusMessage = Result.Message;
        FocusUndoable = Orchestrator->CountUndoableChanges(FocusTaskId);
    }
    return FReply::Handled();
}

namespace
{
    FUEAssistActionPlan SingleToolPlan(const TCHAR* Tool, const TCHAR* Summary)
    {
        FUEAssistActionPlan Plan;
        Plan.Summary = Summary;
        FUEAssistAction Action;
        Action.Tool = Tool;
        Action.Args = MakeShared<FJsonObject>();
        Plan.Actions.Add(Action);
        return Plan;
    }
}

FReply SUEAssistPanel::OnSmokeTestClicked()
{
    ApplyToolPlan(SingleToolPlan(TEXT("run_smoke_test"), TEXT("Test du sandbox : 10 cubes, une lumière directionnelle et un brouillard.")), TEXT("Smoke test"));
    return FReply::Handled();
}

FReply SUEAssistPanel::OnClearSandboxClicked()
{
    ApplyToolPlan(SingleToolPlan(TEXT("clear_ai_actors"), TEXT("Supprimer tous les acteurs créés par UE Assist dans le niveau courant.")), TEXT("Nettoyage"));
    return FReply::Handled();
}

FReply SUEAssistPanel::OnSandboxLevelClicked()
{
    ApplyToolPlan(SingleToolPlan(TEXT("create_sandbox_level"), TEXT("Créer et ouvrir un niveau vide dans la racine autorisée.")), TEXT("Niveau bac à sable"));
    return FReply::Handled();
}

FReply SUEAssistPanel::OnCompileBlueprintsClicked()
{
    ApplyToolPlan(SingleToolPlan(TEXT("compile_blueprints"), TEXT("Compiler les Blueprints du projet.")), TEXT("Compilation des Blueprints"));
    return FReply::Handled();
}

FReply SUEAssistPanel::OnAssetsReportClicked()
{
    FString Path;
    FString Error;
    if (FUEAssistProjectMemory::ExportAssetsReport(Path, Error))
    {
        StatusMessage = TEXT("Rapport écrit : ") + Path;
        FPlatformProcess::ExploreFolder(*Path);
    }
    else
    {
        StatusMessage = Error;
    }
    return FReply::Handled();
}

FReply SUEAssistPanel::OnWizardClicked()
{
    SUEAssistWizard::Open(Orchestrator);
    return FReply::Handled();
}

FReply SUEAssistPanel::OnBrowseModelClicked()
{
    UUEAssistSettings* Settings = GetMutableDefault<UUEAssistSettings>();
    const FString CurrentModel = Settings->GetMainModel();
    const FString StartDir = CurrentModel.IsEmpty() ? Settings->ModelsRootPath.Path : FPaths::GetPath(CurrentModel);
    FString File;
    if (!SUEAssistWizard::BrowseForModel(AsShared(), StartDir, File))
    {
        return FReply::Handled();
    }
    Settings->MainModelPath.FilePath = File;
    Settings->RememberModel(File);
    Settings->SaveConfig();
    RefreshModelOptions();
    if (ModelCombo.IsValid())
    {
        ModelCombo->RefreshOptions();
        ModelCombo->SetSelectedItem(SelectedModel);
    }
    StatusMessage = TEXT("Modèle choisi : ") + File;
    RefreshStatusLines();
    return FReply::Handled();
}

FReply SUEAssistPanel::OnImportModelsClicked()
{
    IDesktopPlatform* DesktopPlatform = FDesktopPlatformModule::Get();
    UUEAssistSettings* Settings = GetMutableDefault<UUEAssistSettings>();
    const FString CurrentModel = Settings->GetMainModel();
    const FString StartDir = CurrentModel.IsEmpty() ? Settings->ModelsRootPath.Path : FPaths::GetPath(CurrentModel);
    FString Folder;
    if (!DesktopPlatform || !DesktopPlatform->OpenDirectoryDialog(FSlateApplication::Get().FindBestParentWindowHandleForDialogs(AsShared()),
        TEXT("Dossier de modèles à importer"), StartDir, Folder))
    {
        return FReply::Handled();
    }
    // Headers only (a few MB at most per file): fast even on large folders.
    const FUEAssistModelImport Import = UEAssist::ModelLibrary::ScanFolder(Folder);
    if (Import.TextModels.IsEmpty() && !Import.HasImageSetup())
    {
        StatusMessage = TEXT("Import : ") + Import.Describe();
        return FReply::Handled();
    }
    const FText Message = FText::FromString(Import.Describe()
        + (Import.HasImageSetup() ? TEXT("\n\nLa configuration image actuelle sera remplacée.") : TEXT(""))
        + TEXT("\n\nImporter ?"));
    if (FMessageDialog::Open(EAppMsgType::YesNo, Message, LOCTEXT("ImportTitle", "Importer des modèles")) != EAppReturnType::Yes)
    {
        return FReply::Handled();
    }
    UEAssist::ModelLibrary::Apply(Import, *Settings);
    Settings->SaveConfig();
    RefreshModelOptions();
    if (ModelCombo.IsValid())
    {
        ModelCombo->RefreshOptions();
        ModelCombo->SetSelectedItem(SelectedModel);
    }
    StatusMessage = FString::Printf(TEXT("Import : %d modèle(s) de texte%s."), Import.TextModels.Num(), Import.HasImageSetup() ? TEXT(", génération d'image configurée") : TEXT(""));
    RefreshStatusLines();
    return FReply::Handled();
}

FReply SUEAssistPanel::OnAboutClicked()
{
    static const FString RepoUrl = TEXT("https://github.com/busy-work0/UE-Assist");
    const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("UEAssist"));
    const FString Version = Plugin.IsValid() ? Plugin->GetDescriptor().VersionName : FString(TEXT("?"));
    const FString Pro = UEAssist::Extensions::FindPro();
    const FString Extensions = UEAssist::Extensions::Describe();

    auto Line = [](const FString& Text, bool bBold = false)
    {
        return SNew(STextBlock).Text(FText::FromString(Text)).AutoWrapText(true)
            .Font(bBold ? FAppStyle::GetFontStyle("HeadingExtraSmall") : FAppStyle::GetFontStyle("NormalText"));
    };
    auto Link = [](const FString& Text, const FString& Url)
    {
        return SNew(SHyperlink).Text(FText::FromString(Text)).OnNavigate_Lambda([Url]() { FPlatformProcess::LaunchURL(*Url, nullptr, nullptr); });
    };

    TSharedRef<SWindow> Window = SNew(SWindow)
        .Title(LOCTEXT("AboutWindow", "À propos de UE Assist"))
        .ClientSize(FVector2D(460.0f, 300.0f))
        .SupportsMaximize(false)
        .SupportsMinimize(false)
        .SizingRule(ESizingRule::FixedSize)
        [
            SNew(SBorder).Padding(14.0f)
            [
                SNew(SVerticalBox)
                + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 6) [ Line(TEXT("UE Assist ") + Version, true) ]
                + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 2) [ Line(TEXT("Licence MIT, gratuit et open source.")) ]
                + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 2) [ Line(TEXT("Développé par busy-work0, avec l'assistance de Claude (Anthropic).")) ]
                + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 10) [ Link(TEXT("Code source, aide et retours (GitHub)"), RepoUrl) ]
                + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 2)
                [ Line(Extensions.IsEmpty() ? FString(TEXT("Extensions : aucune.")) : TEXT("Extensions : ") + Extensions) ]
                + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 2)
                [
                    Line(Pro.IsEmpty()
                        ? FString(TEXT("UE Assist Pro : pas installé. Module payant prévu (achat unique, sur Fab) : agent avancé et outils de studio, en plus de ce plugin qui reste complet et gratuit."))
                        : TEXT("UE Assist Pro : actif (") + Pro + TEXT(")."))
                ]
                + SVerticalBox::Slot().AutoHeight()
                [ Link(TEXT("Feuille de route"), RepoUrl + TEXT("#roadmap-and-pro-version-planned")) ]
            ]
        ];
    FSlateApplication::Get().AddWindowAsNativeChild(Window, FSlateApplication::Get().FindWidgetWindow(AsShared()).ToSharedRef());
    return FReply::Handled();
}

void SUEAssistPanel::RefreshHistory()
{
    HistoryItems.Reset();
    if (Orchestrator.IsValid())
    {
        const TArray<FUEAssistTaskRecord>& Tasks = Orchestrator->GetStore().GetAll();
        for (int32 Index = Tasks.Num() - 1; Index >= 0; --Index)
        {
            HistoryItems.Add(MakeShared<FString>(Tasks[Index].Id));
        }
    }
    if (HistoryList.IsValid())
    {
        HistoryList->RebuildList();
    }
    CapabilityLine = FUEAssistCapabilityStats::Get().Describe();
}

FReply SUEAssistPanel::OnProjectMemoryClicked()
{
    FString Error;
    if (FUEAssistProjectMemory::EnsureScaffold(Error))
    {
        const FString Root = FPaths::ConvertRelativePathToFull(FUEAssistProjectMemory::GetMemoryRoot());
        AppendOutput(TEXT("\n[MÉMOIRE] Mémoire projet prête : ") + Root + TEXT("\n"));
        StatusMessage = TEXT("Mémoire projet prête.");
        if (OnlineMedia.IsValid())
        {
            OnlineMedia->ReloadDefinitions();
        }
        FPlatformProcess::ExploreFolder(*Root);
    }
    else
    {
        AppendOutput(TEXT("\n[ERREUR] ") + Error + TEXT("\n"));
        StatusMessage = TEXT("Mémoire projet : échec.");
    }
    return FReply::Handled();
}

FReply SUEAssistPanel::OnOpenLogsClicked()
{
    const FString Dir = FPaths::ConvertRelativePathToFull(FUEAssistRunLogger::GetLogDir());
    IFileManager::Get().MakeDirectory(*Dir, true);
    FPlatformProcess::ExploreFolder(*Dir);
    return FReply::Handled();
}

FReply SUEAssistPanel::OnKeysClicked()
{
    const UUEAssistSettings* Settings = GetDefault<UUEAssistSettings>();
    TArray<FString> Names;
    Names.AddUnique(Settings->AnthropicApiKeyName);
    Names.AddUnique(Settings->OpenAIApiKeyName);
    if (OnlineMedia.IsValid())
    {
        for (const FUEAssistMediaProviderDef& Def : OnlineMedia->GetDefinitions())
        {
            if (!Def.ApiKeyName.IsEmpty())
            {
                Names.AddUnique(Def.ApiKeyName);
            }
        }
    }
    Names.RemoveAll([](const FString& Name) { return Name.TrimStartAndEnd().IsEmpty(); });
    SUEAssistKeysDialog::Open(Names);
    RefreshStatusLines();
    return FReply::Handled();
}

FReply SUEAssistPanel::OnOpenSettings(FName Section)
{
    if (ISettingsModule* SettingsModule = FModuleManager::GetModulePtr<ISettingsModule>(TEXT("Settings")))
    {
        SettingsModule->ShowViewer(TEXT("Project"), TEXT("Plugins"), Section);
    }
    return FReply::Handled();
}

void SUEAssistPanel::AppendOutput(const FString& Text)
{
    OutputBuffer += Text;
    if (OutputBuffer.Len() > MaxOutputChars)
    {
        OutputBuffer.RightInline(MaxOutputChars * 3 / 4);
    }
    bOutputDirty = true;
}

void SUEAssistPanel::ClearOutput()
{
    OutputBuffer.Reset();
    bOutputDirty = true;
}

EActiveTimerReturnType SUEAssistPanel::OnTimer(double CurrentTime, float DeltaTime)
{
    PendingConfirm = Orchestrator.IsValid() ? Orchestrator->GetPendingConfirmation() : TOptional<UEAssist::FConfirmRequest>();
    const FString ShownKey = PendingConfirm.IsSet() ? PendingConfirm->Key() : FString();
    if (ShownKey != PendingShownKey)
    {
        // A new request: its buttons wait a moment (see BuildConfirmBox).
        PendingShownKey = ShownKey;
        PendingShownAt = FPlatformTime::Seconds();
    }
    // Output is redrawn at most 10 times per second instead of once per streamed token.
    if (bOutputDirty && OutputBox.IsValid())
    {
        bOutputDirty = false;
        OutputBox->SetText(FText::FromString(OutputBuffer));
        OutputBox->ScrollTo(ETextLocation::EndOfDocument);
    }
    if (CurrentTime - LastStatusRefresh >= 0.5)
    {
        LastStatusRefresh = CurrentTime;
        RefreshStatusLines();
    }
    return EActiveTimerReturnType::Continue;
}

void SUEAssistPanel::RefreshStatusLines()
{
    FocusUndoable = Orchestrator.IsValid() && !FocusTaskId.IsEmpty() ? Orchestrator->CountUndoableChanges(FocusTaskId) : 0;
    TArray<FString> Parts;
    if (LocalServer.IsValid())
    {
        Parts.Add(LocalServer->DescribeStatus());
    }
    Parts.Add(FUEAssistOnlineSession::Get().Describe());
    ResourcesLine = FString::Join(Parts, TEXT("  |  "));

    AdviceLine = ModelAdvice();
    if (LocalServer.IsValid() && IsLocalEngine())
    {
        const FUEAssistServerStatus& Status = LocalServer->GetStatus();
        const FString ServerAdvice = Status.State == EUEAssistServerState::Ready || Status.State == EUEAssistServerState::Loading ? Status.Tuning.Advice
            : (Status.State == EUEAssistServerState::Failed ? Status.LastError.Left(400) : FString());
        if (!ServerAdvice.IsEmpty())
        {
            AdviceLine = AdviceLine.IsEmpty() ? ServerAdvice : AdviceLine + TEXT(" ") + ServerAdvice;
        }
    }

    if (!Orchestrator.IsValid())
    {
        return;
    }
    const FUEAssistRouteDecision Decision = Orchestrator->PreviewRoute(MakeSpec(false));
    RouteLine = Decision.Kind == EUEAssistRouteKind::None
        ? TEXT("Indisponible : ") + Decision.Reason
        : TEXT("Route : ") + Decision.Reason;
    if (!Decision.Hint.IsEmpty())
    {
        RouteLine += TEXT("  ") + Decision.Hint;
    }

    const int32 Queued = Orchestrator->CountQueued();
    FString Paused;
    const bool bPaused = Orchestrator->IsQueuePaused(&Paused);
    if (!Orchestrator->IsBusy())
    {
        StepLine = bPaused ? Paused : (Queued > 0 ? FString::Printf(TEXT("%d tâche(s) en file."), Queued) : FString());
    }
    else if (Queued > 0 && !StepLine.Contains(TEXT("en file")))
    {
        StepLine += FString::Printf(TEXT("  |  %d en file"), Queued);
    }
}

void SUEAssistPanel::ShowConversation(const FString& InConversationId, const FString& FocusId)
{
    ClearOutput();
    bool bFirst = true;
    for (const FString& Id : Orchestrator->GetConversationTasks(InConversationId))
    {
        const FUEAssistTaskRecord* Turn = Orchestrator->GetStore().Find(Id);
        if (!Turn)
        {
            continue;
        }
        if (!bFirst)
        {
            AppendOutput(TEXT("\n\n────────────────────────────────\n"));
        }
        bFirst = false;
        AppendOutput(FString::Printf(TEXT("[Toi] (%s) %s\n"), *Turn->Id, *Turn->Prompt.Left(4000)));
        if (Turn->Attachments.Num() > 0)
        {
            AppendOutput(TEXT("[Pièces jointes] ") + UEAssist::Attachments::Describe(Turn->Attachments) + TEXT("\n"));
        }
        AppendOutput(TEXT("\n[IA]\n"));
        if (!Turn->Answer.IsEmpty())
        {
            AppendOutput(Turn->Answer);
        }
        else if (Turn->IsFinished())
        {
            const FString Detail = Turn->LastError.IsEmpty() ? Turn->ResultSummary : Turn->LastError;
            AppendOutput(FString::Printf(TEXT("(%s) %s"), FUEAssistTaskStore::StatusLabel(Turn->Status), *Detail));
        }
        else if (Turn->Status == EUEAssistTaskStatus::Queued && Id != FocusId)
        {
            // The focused task streams its answer here as soon as it starts.
            AppendOutput(TEXT("(en file)"));
        }
    }
    const FUEAssistTaskRecord* Focus = Orchestrator->GetStore().Find(FocusId);
    StatusMessage = Focus ? FString::Printf(TEXT("%s : %s (conversation)"), *Focus->Id, FUEAssistTaskStore::StatusLabel(Focus->Status)) : TEXT("Conversation.");
}

FString SUEAssistPanel::DescribeAttachments() const
{
    if (PendingAttachments.IsEmpty())
    {
        return FString();
    }
    return FString::Printf(TEXT("Pièces jointes (%d) : %s"), PendingAttachments.Num(), *UEAssist::Attachments::Describe(PendingAttachments));
}

FReply SUEAssistPanel::OnAttachClicked()
{
    IDesktopPlatform* DesktopPlatform = FDesktopPlatformModule::Get();
    if (!DesktopPlatform || !FSlateApplication::IsInitialized())
    {
        return FReply::Handled();
    }
    const void* ParentWindow = FSlateApplication::Get().FindBestParentWindowHandleForDialogs(AsShared());
    TArray<FString> Files;
    if (!DesktopPlatform->OpenFileDialog(ParentWindow, TEXT("Joindre des fichiers"), FString(), FString(), UEAssist::Attachments::FileDialogFilter(), EFileDialogFlags::Multiple, Files))
    {
        return FReply::Handled();
    }
    TArray<FString> Errors;
    for (const FString& File : Files)
    {
        const FString Full = FPaths::ConvertRelativePathToFull(File);
        FUEAssistAttachment Attachment;
        FString Error;
        // Checked now (type, size) so a bad file is refused here rather than when the task runs.
        if (!UEAssist::Attachments::Load(Full, Attachment, Error))
        {
            Errors.Add(Error);
            continue;
        }
        PendingAttachments.AddUnique(Full);
    }
    StatusMessage = Errors.IsEmpty() ? DescribeAttachments() : FString::Join(Errors, TEXT(" "));
    RefreshStatusLines();
    return FReply::Handled();
}

FReply SUEAssistPanel::OnClearAttachmentsClicked()
{
    PendingAttachments.Reset();
    StatusMessage = TEXT("Pièces jointes retirées.");
    RefreshStatusLines();
    return FReply::Handled();
}

FReply SUEAssistPanel::OnNewConversationClicked()
{
    ConversationId.Reset();
    FocusTaskId.Reset();
    ClearOutput();
    StatusMessage = TEXT("Nouvelle conversation : le modèle repart de zéro.");
    return FReply::Handled();
}

FReply SUEAssistPanel::OnPauseClicked()
{
    if (Orchestrator.IsValid())
    {
        Orchestrator->SetPaused(!Orchestrator->IsPausedByUser());
        StatusMessage = Orchestrator->IsPausedByUser()
            ? TEXT("File en pause : la tâche en cours se termine, les suivantes attendent REPRENDRE.")
            : TEXT("File reprise.");
        RefreshStatusLines();
    }
    return FReply::Handled();
}

FString SUEAssistPanel::ModelAdvice() const
{
    if (!IsLocalEngine())
    {
        return FString();
    }
    const UUEAssistSettings* Settings = GetDefault<UUEAssistSettings>();
    const FString Model = Settings->GetMainModel();
    TArray<FString> Advice;
    const EUEAssistWorkType Work = SelectedWork.IsValid() ? static_cast<EUEAssistWorkType>(SelectedWork->Value) : EUEAssistWorkType::TextCode;
    const bool bStructured = Work == EUEAssistWorkType::UnrealActions || Work == EUEAssistWorkType::PythonScript || Work == EUEAssistWorkType::CppCode || Work == EUEAssistWorkType::Agent;
    if (bStructured && !Model.IsEmpty())
    {
        double* Cached = ModelBillions.Find(Model);
        if (!Cached)
        {
            double Billions = UEAssist::Tuning::ParseBillions(FPaths::GetBaseFilename(Model));
            if (Billions <= 0.0 && FPaths::FileExists(Model))
            {
                const FUEAssistGgufInfo Info = UEAssist::Gguf::ReadInfo(Model);
                Billions = UEAssist::Tuning::ParseBillions(Info.SizeLabel);
                if (Billions <= 0.0)
                {
                    Billions = UEAssist::Tuning::ParseBillions(Info.Name);
                }
            }
            Cached = &ModelBillions.Add(Model, Billions);
        }
        if (*Cached > 0.0 && *Cached < 7.0)
        {
            Advice.Add(FString::Printf(TEXT("Petit modèle (%.1fB) : pour les plans, scripts et code, un modèle de 7B ou plus réussit bien plus souvent. Sinon : moteur En ligne, ou Réglages > Équipe > Escalade automatique en ligne."), *Cached));
        }
    }
    const bool bImages = PendingAttachments.ContainsByPredicate([](const FString& Path)
    {
        const FString Extension = FPaths::GetExtension(Path).ToLower();
        return Extension == TEXT("png") || Extension == TEXT("jpg") || Extension == TEXT("jpeg") || Extension == TEXT("webp") || Extension == TEXT("gif");
    });
    if (bImages && (!Settings->bEnableVision || UEAssist::LlamaBuilds::FindProjector(Model, Settings->VisionProjectorPath.FilePath).IsEmpty()))
    {
        Advice.Add(TEXT("Image jointe : le modèle local actuel n'a pas de projecteur vision (mmproj*.gguf à côté du modèle) et ne pourra pas la lire."));
    }
    return FString::Join(Advice, TEXT(" "));
}

#undef LOCTEXT_NAMESPACE
