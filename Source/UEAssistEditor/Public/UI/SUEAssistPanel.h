#pragma once

#include "CoreMinimal.h"
#include "AI/CapabilityRouter.h"
#include "Runtime/UEAssistConfirm.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/Views/SListView.h"

class SMultiLineEditableTextBox;
class FAgentOrchestrator;
class FUEAssistToolRegistry;
class FLocalLlamaServer;
class FOnlineMediaJobProvider;
class ITableRow;
class STableViewBase;
struct FUEAssistActionPlan;
struct FUEAssistTaskResult;

template<typename OptionType> class SComboBox;

struct FUEAssistPanelOption
{
    FText Label;
    int32 Value = 0;
    FString Path;
};

using FUEAssistPanelOptionPtr = TSharedPtr<FUEAssistPanelOption>;
using FUEAssistHistoryRowPtr = TSharedPtr<FString>;

class SUEAssistPanel : public SCompoundWidget
{
public:
    SLATE_BEGIN_ARGS(SUEAssistPanel) {}
        SLATE_ARGUMENT(TSharedPtr<FAgentOrchestrator>, Orchestrator)
        SLATE_ARGUMENT(TSharedPtr<FUEAssistToolRegistry>, ToolRegistry)
        SLATE_ARGUMENT(TSharedPtr<FLocalLlamaServer>, LocalServer)
        SLATE_ARGUMENT(TSharedPtr<FOnlineMediaJobProvider>, OnlineMedia)
    SLATE_END_ARGS()

    virtual ~SUEAssistPanel() override;
    void Construct(const FArguments& InArgs);

private:
    TSharedRef<SWidget> MakeCombo(TArray<FUEAssistPanelOptionPtr>* Options, FUEAssistPanelOptionPtr* Selected, TFunction<void()> OnChanged, TSharedPtr<SComboBox<FUEAssistPanelOptionPtr>>* OutCombo = nullptr);
    TSharedRef<SWidget> MakeButton(const FText& Label, const FText& ToolTip, FOnClicked OnClicked, TAttribute<bool> IsEnabled = true);
    TSharedRef<SWidget> BuildConfirmBox();
    TSharedRef<SWidget> BuildTaskView();
    TSharedRef<SWidget> BuildHistoryView();
    TSharedRef<ITableRow> MakeHistoryRow(FUEAssistHistoryRowPtr Item, const TSharedRef<STableViewBase>& Owner);
    void BuildOptions();
    void RefreshModelOptions();
    void RefreshHistory();

    FUEAssistTaskSpec MakeSpec(bool bPlanOnly) const;
    bool IsLocalEngine() const;
    bool IsTextWork() const;
    // Texte / Code and Agent keep a conversation.
    bool IsChatWork() const;
    bool IsBusy() const;
    bool FocusAwaitsApproval() const;

    FReply OnRunClicked();
    FReply OnPlanClicked();
    FReply OnApplyClicked();
    FReply OnRejectClicked();
    FReply OnCancelClicked();
    // Appliquer / Refuser on the agent's pending request; DÉFAIRE LA TÂCHE on the shown task.
    FReply OnConfirmAnswered(bool bApprove);
    FReply OnUndoTaskClicked();
    FReply OnSmokeTestClicked();
    FReply OnClearSandboxClicked();
    FReply OnSandboxLevelClicked();
    FReply OnCompileBlueprintsClicked();
    FReply OnProjectMemoryClicked();
    FReply OnAssetsReportClicked();
    FReply OnOpenLogsClicked();
    FReply OnKeysClicked();
    FReply OnWizardClicked();
    FReply OnBrowseModelClicked();
    FReply OnImportModelsClicked();
    FReply OnAboutClicked();
    FReply OnAttachClicked();
    FReply OnClearAttachmentsClicked();
    FReply OnNewConversationClicked();
    FReply OnPauseClicked();
    FReply OnOpenSettings(FName Section);

    void RunPrompt(bool bPlanOnly);
    void ShowTask(const FString& TaskId);
    // Chat view: every exchange of the conversation, oldest first.
    void ShowConversation(const FString& InConversationId, const FString& FocusId);
    FString DescribeAttachments() const;
    // Advice for the selected local model and work (small model for plans/code, image without vision).
    FString ModelAdvice() const;
    void HandleResult(const FUEAssistTaskResult& Result);
    void ApplyToolPlan(const FUEAssistActionPlan& Plan, const FString& Label);

    void OnTaskChunk(const FString& TaskId, const FString& Text);
    void OnTaskStatus(const FString& TaskId, const FString& Text);
    void OnTaskFinished(const FUEAssistTaskResult& Result);
    void OnQueueChanged();

    void AppendOutput(const FString& Text);
    void ClearOutput();
    EActiveTimerReturnType OnTimer(double CurrentTime, float DeltaTime);
    void RefreshStatusLines();

    TSharedPtr<FAgentOrchestrator> Orchestrator;
    TSharedPtr<FUEAssistToolRegistry> ToolRegistry;
    TSharedPtr<FLocalLlamaServer> LocalServer;
    TSharedPtr<FOnlineMediaJobProvider> OnlineMedia;

    TArray<FUEAssistPanelOptionPtr> EngineOptions;
    TArray<FUEAssistPanelOptionPtr> WorkOptions;
    TArray<FUEAssistPanelOptionPtr> RouteOptions;
    TArray<FUEAssistPanelOptionPtr> ProfileOptions;
    TArray<FUEAssistPanelOptionPtr> ModelOptions;
    FUEAssistPanelOptionPtr SelectedEngine;
    FUEAssistPanelOptionPtr SelectedWork;
    FUEAssistPanelOptionPtr SelectedRoute;
    FUEAssistPanelOptionPtr SelectedProfile;
    FUEAssistPanelOptionPtr SelectedModel;
    TSharedPtr<SComboBox<FUEAssistPanelOptionPtr>> ModelCombo;

    TSharedPtr<SMultiLineEditableTextBox> PromptBox;
    TSharedPtr<SMultiLineEditableTextBox> OutputBox;
    TSharedPtr<SListView<FUEAssistHistoryRowPtr>> HistoryList;
    TArray<FUEAssistHistoryRowPtr> HistoryItems;
    bool bShowHistory = false;

    // Task whose output, proposal and buttons the panel shows.
    FString FocusTaskId;
    FDelegateHandle ChunkHandle;
    FDelegateHandle StatusHandle;
    FDelegateHandle FinishedHandle;
    FDelegateHandle QueueHandle;

    // Files joined to the next message.
    TArray<FString> PendingAttachments;
    // Current chat conversation (Texte / Code); empty until the first message.
    FString ConversationId;
    // Parameter count (billions) per model path, read once.
    mutable TMap<FString, double> ModelBillions;

    // Request the agent waits for (refreshed by the timer) and the shown task's changes that can be undone together.
    TOptional<UEAssist::FConfirmRequest> PendingConfirm;
    FString PendingShownKey;
    double PendingShownAt = 0.0;
    int32 FocusUndoable = 0;

    FString OutputBuffer;
    bool bOutputDirty = false;
    FString StatusMessage;
    FString StepLine;
    FString ResourcesLine;
    FString AdviceLine;
    FString RouteLine;
    FString CapabilityLine;
    double LastStatusRefresh = 0.0;
};
