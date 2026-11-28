#pragma once

#include "CoreMinimal.h"
#include "AI/CapabilityRouter.h"
#include "AI/UEAssistAgent.h"
#include "AI/UEAssistProposal.h"
#include "Containers/Ticker.h"
#include "Core/UEAssistModelProfile.h"
#include "Runtime/UEAssistConfirm.h"
#include "Runtime/UEAssistTaskStore.h"
#include "Tools/UEAssistToolRegistry.h"

class FProviderRegistry;
class FOnlineMediaJobProvider;
class FLocalImageGenerator;
class FUEAssistAgentTools;
class IUEAssistAgentPolicy;
struct FUEAssistAgentContext;

struct FUEAssistTaskResult
{
    FString TaskId;
    EUEAssistTaskStatus Status = EUEAssistTaskStatus::Done;
    FUEAssistResponse Response;
    FUEAssistRouteDecision Route;
    // Action plans: parsed plan (even when invalid, for display) and the validation error.
    TSharedPtr<FUEAssistActionPlan> Plan;
    FString PlanError;
    // Plan, script or code waiting for APPLIQUER.
    TSharedPtr<FUEAssistProposal> Proposal;
    // Media: outcome of the import into Unreal.
    bool bHasMedia = false;
    FUEAssistToolResult Import;
};

using FUEAssistTaskCallback = TFunction<void(const FUEAssistTaskResult&)>;

DECLARE_MULTICAST_DELEGATE_TwoParams(FOnUEAssistTaskText, const FString& /*TaskId*/, const FString& /*Text*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnUEAssistTaskFinished, const FUEAssistTaskResult&);
DECLARE_MULTICAST_DELEGATE(FOnUEAssistQueueChanged);

/**
 * Persistent task queue (Saved/UE_ASSIST/task_state.json). One model job runs at a time; plans, Python scripts
 * and C++ changes become proposals the user applies. Execution failures (Python exception, compiler errors) are sent
 * back to the model up to the project's correction limit, then the task waits for a user decision.
 */
class UEASSISTEDITOR_API FAgentOrchestrator : public TSharedFromThis<FAgentOrchestrator>
{
public:
    // StorePath: empty for the project's task_state.json (tests use a temporary file).
    void Initialize(TSharedRef<FProviderRegistry> InProviders, TSharedPtr<FUEAssistToolRegistry> InTools,
        TSharedPtr<FOnlineMediaJobProvider> InOnlineMedia, const FString& StorePath = FString());
    void Shutdown();
    // Images generated on this PC (stable-diffusion.cpp).
    void SetLocalImageGenerator(TSharedPtr<FLocalImageGenerator> InLocalImage) { LocalImage = InLocalImage; }

    FUEAssistRouteDecision PreviewRoute(const FUEAssistTaskSpec& Spec) const;

    // Adds a task to the queue; the callbacks only concern this task.
    FString Submit(const FUEAssistTaskSpec& Spec, FUEAssistTaskCallback OnFinished = nullptr, FUEAssistChunkCallback OnChunk = nullptr, FUEAssistStatusCallback OnStatus = nullptr);
    void RunTask(const FUEAssistTaskSpec& Spec, FUEAssistChunkCallback OnChunk, FUEAssistStatusCallback OnStatus, FUEAssistTaskCallback OnComplete);
    void Cancel(const FString& Reason = FString());
    bool CancelQueued(const FString& TaskId);

    // APPLIQUER / REJETER on a proposal; restore the files written by a code task; queue the same request again.
    FUEAssistToolResult ApplyProposal(const FString& TaskId);
    bool RejectProposal(const FString& TaskId);
    FUEAssistToolResult RestoreFiles(const FString& TaskId);
    FString Relaunch(const FString& TaskId, TOptional<EUEAssistEngine> Engine = TOptional<EUEAssistEngine>());
    TSharedPtr<FUEAssistProposal> GetProposal(const FString& TaskId);

    // Agent step stopped at its confirmation, waiting for Appliquer / Refuser in the panel (the editor stays usable).
    TOptional<UEAssist::FConfirmRequest> GetPendingConfirmation() const;
    // RequestKey: Key() of the request the user saw; an answer to any other request (already replaced) is ignored.
    void AnswerConfirmation(const FString& RequestKey, bool bApprove);

    // DÉFAIRE LA TÂCHE: the level changes a task made in this editor session (agent steps, applied plan or script),
    // undone in one go while they are the most recent ones.
    int32 CountUndoableChanges(const FString& TaskId) const;
    FUEAssistToolResult UndoTask(const FString& TaskId);

    // After an editor restart: reads the result of builds made while the editor was closed, then restarts the queue.
    void ResumeAfterRestart();

    FUEAssistTaskStore& GetStore() { return Store; }
    bool IsBusy() const { return bRunning; }
    bool IsUsingLocalModel() const;
    // The queue waits while a script or code proposal is pending (the next task may depend on it) or the user paused it.
    bool IsQueuePaused(FString* OutReason = nullptr) const;
    // PAUSE / REPRENDRE: the running task finishes, queued tasks wait until the queue is resumed.
    void SetPaused(bool bPaused);
    bool IsPausedByUser() const { return bUserPaused; }
    // Earlier exchanges of a conversation, oldest first (finished text tasks with an answer), without ExcludeTaskId.
    TArray<FString> GetConversationTasks(const FString& ConversationId) const;
    FString GetCurrentTaskId() const { return bRunning ? Run.TaskId : FString(); }
    int32 CountQueued() const;

    FOnUEAssistTaskText OnTaskChunk;
    FOnUEAssistTaskText OnTaskStatus;
    FOnUEAssistTaskFinished OnTaskFinished;
    FOnUEAssistQueueChanged OnQueueChanged;
    // TaskId, title of the request: an agent step waits for the user (the module shows a notification).
    FOnUEAssistTaskText OnConfirmationRequested;

    // Automation tests: injects a proposal (e.g. a broken script) and controls what happens around external builds.
    FString SubmitProposalForTests(const FUEAssistTaskSpec& Spec, const FUEAssistProposal& Proposal);
    void SetExternalBuildOptionsForTests(bool bInRelaunchEditor, bool bInQuitEditor)
    {
        bRelaunchAfterBuild = bInRelaunchEditor;
        bQuitEditorForBuild = bInQuitEditor;
    }

private:
    enum class ERole : uint8
    {
        Director,
        PlanOnly,
        Coder,
        TeamCoder,
        Actions,
        Python,
        Code,
        Reviewer,
        Agent
    };

    struct FTaskCallbacks
    {
        FUEAssistTaskCallback OnFinished;
        FUEAssistChunkCallback OnChunk;
        FUEAssistStatusCallback OnStatus;
    };

    // State of the model job in progress (one at a time).
    struct FRunState
    {
        uint64 Id = 0;
        FString TaskId;
        FUEAssistTaskSpec Spec;
        FUEAssistRouteDecision Route;
        FUEAssistUsage Usage;
        EUEAssistProposalKind Kind = EUEAssistProposalKind::None;
        // Validation retries inside one generation (invalid JSON, rejected plan, forbidden path).
        int32 FormatRetries = 0;
        int32 ReadRounds = 0;
        TMap<FString, FString> ReadFiles;
        // Execution failure sent back to the model (Python exception, compiler diagnostics).
        FString Feedback;
        // Appended to the next generation: validator rejection or reviewer remarks.
        FString Revision;
        bool bCorrection = false;
        TSet<FString> CorrectionScope;
        FString PreviousProposal;
        bool bReviewed = false;
        FString ReviewNotes;
        bool bReviewIssuesLeft = false;
        // Reviewers that gave no usable answer (request failed, invalid JSON): never counted as approvals.
        int32 ReviewFailures = 0;
        // Last model answer of the generation: its timing and model name are shown with the proposal.
        FUEAssistResponse LastResponse;
        // Files joined to the task, read when it starts.
        TArray<FUEAssistAttachment> Attachments;
        // Agent mode: tools, steps done, consecutive errors or repeats, and whether the next step must answer.
        TSharedPtr<FUEAssistAgentTools> AgentTools;
        // Policy of the task (an extension's, or the built-in one) and what it chose for the current step.
        TSharedPtr<IUEAssistAgentPolicy> AgentPolicy;
        TArray<FUEAssistAgentToolSpec> AgentStepTools;
        int32 AgentMaxSteps = 15;
        FString AgentExtraInstructions;
        TArray<FUEAssistAgentStep> AgentSteps;
        int32 AgentStrikes = 0;
        bool bAgentFinalOnly = false;
        // Local agent: profile of the model the provider really loads (read once; empty path online) and what this
        // task's steps taught about it (format: valid step; tool: call worked). Stored once, when the task ends.
        FUEAssistModelProfile AgentProfile;
        FUEAssistEvidence AgentFormatEvidence;
        FUEAssistEvidence AgentToolEvidence;
        // Agent step stopped at its confirmation, the request shown in the panel, and the requests approved for the
        // current step (its tool runs again and finds its exact request approved).
        TOptional<FUEAssistAgentStep> PendingStep;
        TOptional<UEAssist::FConfirmRequest> PendingConfirm;
        TSet<FString> ApprovedConfirms;
    };

    FUEAssistRequest MakeRequest(const FString& Prompt, ERole Role) const;
    // Adds the task's attachments and, for chat, the earlier exchanges of the conversation.
    void AddTaskContext(FUEAssistRequest& Request, bool bWithHistory) const;
    TArray<FUEAssistTurn> BuildHistory(int32 PromptChars) const;
    // Local engine gave up (corrections exhausted, invalid proposals): the same request goes online when allowed.
    bool MaybeEscalateOnline(const FString& TaskId);
    TSharedRef<FJsonObject> MakeSchema(EUEAssistProposalKind Kind) const;
    static TSharedRef<FJsonObject> MakeReviewSchema();

    void SchedulePump();
    void Pump();
    void StartTask(const FString& TaskId);
    void RunProvider(uint64 RunId, const FString& ProviderId, const FUEAssistRequest& Request, bool bStreamToUser, TFunction<void(const FUEAssistResponse&)> OnDone);
    void RunText(uint64 RunId);
    void RunLocalTeam(uint64 RunId);
    void RunMedia(uint64 RunId);
    void RunAgentStep(uint64 RunId);
    void OnAgentResponse(uint64 RunId, const FUEAssistResponse& Response);
    // Runs the step's tool; stops at a confirmation (asked in the panel) or ends the step. bAfterApproval: run again
    // once the user approved its request.
    void RunAgentTool(uint64 RunId, FUEAssistAgentStep&& Step, bool bAfterApproval = false);
    // Reliability evidence, transcript line, then the next step. bDeclinedByUser: refused in the panel.
    void FinishAgentStep(uint64 RunId, FUEAssistAgentStep&& Step, bool bDeclinedByUser);
    void RecordChanges(const FString& TaskId, const TArray<FGuid>& Transactions);
    // Package of the level the editor writes into (part of a confirmation's identity).
    static FString CurrentLevelName();

    // Proposal pipeline: generate -> parse/validate (bounded retries) -> optional review -> present.
    void Generate(uint64 RunId);
    FString BuildGenerationPrompt() const;
    FString GenerationProvider() const;
    void OnGenerated(uint64 RunId, const FUEAssistResponse& Response);
    bool ParseProposal(const FUEAssistResponse& Response, FUEAssistProposal& OutProposal, FString& OutError, bool& bOutNeedsMoreContext);
    bool RetryGeneration(uint64 RunId, const FString& RawAnswer, const FString& Error);
    void Review(uint64 RunId, TSharedRef<FUEAssistProposal> Proposal, int32 ReviewerIndex, TArray<FString> Issues);
    TArray<FString> ReviewerProviders() const;
    void Present(uint64 RunId, TSharedRef<FUEAssistProposal> Proposal);

    // Execution and correction loop.
    FUEAssistToolResult ExecuteProposal(const FString& TaskId, const FUEAssistProposal& Proposal);
    FUEAssistToolResult ExecuteCode(const FString& TaskId, const FUEAssistProposal& Proposal);
    void HandleExecutionFailure(const FString& TaskId, const FString& Error);
    // bBroadcast false: the caller broadcasts the full result itself (FinishRun), so listeners hear the end once.
    void CompleteTask(const FString& TaskId, EUEAssistTaskStatus Status, const FString& Detail, bool bRecordCapability, bool bBroadcast = true);
    void StoreProposal(const FString& TaskId, const FUEAssistProposal& Proposal, bool bKeepContents);

    void Emit(uint64 RunId, const FString& Text);
    void SetStatus(uint64 RunId, const FString& Text);
    bool IsCurrent(uint64 RunId) const { return bRunning && RunId == Run.Id; }
    void FinishRun(uint64 RunId, FUEAssistTaskResult&& Result, EUEAssistTaskStatus Status);
    void Broadcast(const FUEAssistTaskResult& Result);
    FUEAssistTaskSpec SpecFromRecord(const FUEAssistTaskRecord& Record) const;

    TSharedPtr<FProviderRegistry> Providers;
    TSharedPtr<FUEAssistToolRegistry> Tools;
    TSharedPtr<FOnlineMediaJobProvider> OnlineMedia;
    TSharedPtr<FLocalImageGenerator> LocalImage;
    FCapabilityRouter Router;
    FUEAssistTaskStore Store;

    bool bRunning = false;
    uint64 RunCounter = 0;
    FRunState Run;
    TMap<FString, FTaskCallbacks> Callbacks;
    TMap<FString, TSharedPtr<FUEAssistProposal>> Proposals;
    // Undo transactions created by each task in this editor session (they do not survive a restart).
    TMap<FString, TArray<FGuid>> TaskChanges;
    FString CancelReason;
    FTSTicker::FDelegateHandle CancelWatchdog;
    FTSTicker::FDelegateHandle PumpTicker;
    bool bRelaunchAfterBuild = true;
    bool bQuitEditorForBuild = true;
    bool bRecordCapabilities = true;
    bool bUserPaused = false;
};
