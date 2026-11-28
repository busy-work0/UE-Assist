#include "AI/AgentOrchestrator.h"

#include "AI/UEAssistBuild.h"
#include "AI/UEAssistPython.h"
#include "AI/ProviderRegistry.h"
#include "Core/UEAssistAttachments.h"
#include "Core/UEAssistDiagnostics.h"
#include "Core/UEAssistJson.h"
#include "Editor.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "UEAssistSettings.h"
#include "FileHelpers.h"
#include "HAL/PlatformProcess.h"
#include "Media/LocalImageGenerator.h"
#include "Media/UEAssistMediaImporter.h"
#include "Media/OnlineMediaJobProvider.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Runtime/UEAssistCapabilityStats.h"
#include "Runtime/UEAssistConfirm.h"
#include "Runtime/UEAssistFileChanges.h"
#include "Runtime/UEAssistOnlineSession.h"
#include "Runtime/UEAssistProjectMemory.h"
#include "Runtime/UEAssistRunLogger.h"
#include "Runtime/UEAssistUndo.h"
#include "Core/UEAssistTuning.h"
#include "Extension/UEAssistExtension.h"
#include "Tools/UEAssistAgentTools.h"
#include "Tools/UEAssistVerify.h"

#define LOCTEXT_NAMESPACE "UEAssistOrchestrator"

namespace
{
    constexpr int32 MaxFormatRetries = 1;
    constexpr int32 MaxReadRounds = 2;
    constexpr int32 MaxReadFiles = 8;
    constexpr int32 MaxReadChars = 48000;

    FString ProjectDir()
    {
        return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
    }

    FString Tail(const FString& Text, int32 Chars)
    {
        return Text.Len() > Chars ? TEXT("...") + Text.Right(Chars) : Text;
    }

    EUEAssistProposalKind ProposalKindFor(EUEAssistRouteKind Kind)
    {
        switch (Kind)
        {
        case EUEAssistRouteKind::ActionPlan: return EUEAssistProposalKind::ActionPlan;
        case EUEAssistRouteKind::PythonScript: return EUEAssistProposalKind::PythonScript;
        case EUEAssistRouteKind::CodeChange: return EUEAssistProposalKind::CodeChange;
        default: return EUEAssistProposalKind::None;
        }
    }

    bool IsTerminal(EUEAssistTaskStatus Status)
    {
        return Status == EUEAssistTaskStatus::Done || Status == EUEAssistTaskStatus::Failed || Status == EUEAssistTaskStatus::Cancelled
            || Status == EUEAssistTaskStatus::NeedsUserDecision || Status == EUEAssistTaskStatus::Interrupted;
    }

    TSharedRef<FJsonObject> TypeSchema(const TCHAR* Type)
    {
        TSharedRef<FJsonObject> Schema = MakeShared<FJsonObject>();
        Schema->SetStringField(TEXT("type"), Type);
        return Schema;
    }

    struct FSchemaProperty
    {
        const TCHAR* Name;
        TSharedRef<FJsonObject> Schema;
    };

    // Closed object with every property required (the form accepted by local grammars and online structured outputs).
    TSharedRef<FJsonObject> ObjectSchema(std::initializer_list<FSchemaProperty> Properties)
    {
        TSharedRef<FJsonObject> PropertiesJson = MakeShared<FJsonObject>();
        TArray<TSharedPtr<FJsonValue>> Required;
        for (const FSchemaProperty& Property : Properties)
        {
            PropertiesJson->SetObjectField(Property.Name, Property.Schema);
            Required.Add(MakeShared<FJsonValueString>(Property.Name));
        }
        TSharedRef<FJsonObject> Schema = TypeSchema(TEXT("object"));
        Schema->SetBoolField(TEXT("additionalProperties"), false);
        Schema->SetObjectField(TEXT("properties"), PropertiesJson);
        Schema->SetArrayField(TEXT("required"), Required);
        return Schema;
    }

    TSharedRef<FJsonObject> ArraySchema(const TSharedRef<FJsonObject>& Items)
    {
        TSharedRef<FJsonObject> Schema = TypeSchema(TEXT("array"));
        Schema->SetObjectField(TEXT("items"), Items);
        return Schema;
    }

    // Models sometimes wrap code in Markdown fences inside the JSON string.
    FString StripFences(const FString& Text)
    {
        FString Result = Text.TrimStartAndEnd();
        if (Result.StartsWith(TEXT("```")))
        {
            int32 LineEnd = INDEX_NONE;
            if (Result.FindChar(TEXT('\n'), LineEnd))
            {
                Result.RightChopInline(LineEnd + 1);
            }
            Result.TrimEndInline();
            if (Result.EndsWith(TEXT("```")))
            {
                Result.LeftChopInline(3);
            }
        }
        return Result;
    }

    // Model file loaded by a local provider: the main model for the director, the coder model (which falls back to
    // the main one) for the other local roles. Empty for online providers.
    FString LocalModelOf(const FString& ProviderId)
    {
        const UUEAssistSettings* Settings = GetDefault<UUEAssistSettings>();
        if (ProviderId == TEXT("local-director"))
        {
            return Settings->GetMainModel();
        }
        return ProviderId.StartsWith(TEXT("local-")) ? Settings->GetCoderModel() : FString();
    }

    FString ProjectRelative(const FString& Path)
    {
        FString Full = FPaths::ConvertRelativePathToFull(Path);
        FString Base = ProjectDir();
        if (!Base.EndsWith(TEXT("/")))
        {
            Base += TEXT("/");
        }
        FPaths::MakePathRelativeTo(Full, *Base);
        return Full.Replace(TEXT("\\"), TEXT("/"));
    }
}

void FAgentOrchestrator::Initialize(TSharedRef<FProviderRegistry> InProviders, TSharedPtr<FUEAssistToolRegistry> InTools,
    TSharedPtr<FOnlineMediaJobProvider> InOnlineMedia, const FString& StorePath)
{
    Providers = InProviders;
    Tools = InTools;
    OnlineMedia = InOnlineMedia;
    if (!StorePath.IsEmpty())
    {
        // Test orchestrators: own ids (backups, build logs) and no effect on the measured capability scores.
        Store.SetPathForTests(StorePath);
        Store.SetIdPrefix(TEXT("UEA-TEST-"));
        bRecordCapabilities = false;
    }
    Store.Load();
}

void FAgentOrchestrator::Shutdown()
{
    if (bRunning)
    {
        Cancel(TEXT("Arrêt de l'éditeur."));
    }
    for (FTSTicker::FDelegateHandle* Handle : { &CancelWatchdog, &PumpTicker })
    {
        if (Handle->IsValid())
        {
            FTSTicker::RemoveTicker(*Handle);
            Handle->Reset();
        }
    }
    bRunning = false;
    Callbacks.Reset();
    OnTaskChunk.Clear();
    OnTaskStatus.Clear();
    OnTaskFinished.Clear();
    OnQueueChanged.Clear();
    OnConfirmationRequested.Clear();
    Store.Save();
}

bool FAgentOrchestrator::IsUsingLocalModel() const
{
    return bRunning && (Run.Route.Kind == EUEAssistRouteKind::LocalTeam || Run.Route.ProviderId.StartsWith(TEXT("local-")) || GenerationProvider().StartsWith(TEXT("local-")));
}

void FAgentOrchestrator::SetPaused(bool bPaused)
{
    if (bUserPaused == bPaused)
    {
        return;
    }
    bUserPaused = bPaused;
    FUEAssistRunLogger::Append(bPaused ? TEXT("File mise en pause par l'utilisateur.") : TEXT("File reprise par l'utilisateur."));
    OnQueueChanged.Broadcast();
    if (!bPaused)
    {
        SchedulePump();
    }
}

bool FAgentOrchestrator::IsQueuePaused(FString* OutReason) const
{
    if (bUserPaused)
    {
        if (OutReason)
        {
            *OutReason = TEXT("File en pause (bouton PAUSE) : la tâche en cours se termine, les suivantes attendent REPRENDRE.");
        }
        return true;
    }
    for (const FUEAssistTaskRecord& Record : Store.GetAll())
    {
        const bool bPendingProposal = Record.Status == EUEAssistTaskStatus::AwaitingApproval
            && (Record.WorkType == EUEAssistWorkType::PythonScript || Record.WorkType == EUEAssistWorkType::CppCode);
        if (bPendingProposal || Record.Status == EUEAssistTaskStatus::AwaitingBuild)
        {
            if (OutReason)
            {
                *OutReason = FString::Printf(TEXT("File en pause : %s est « %s »."), *Record.Id, FUEAssistTaskStore::StatusLabel(Record.Status));
            }
            return true;
        }
    }
    return false;
}

int32 FAgentOrchestrator::CountQueued() const
{
    int32 Count = 0;
    for (const FUEAssistTaskRecord& Record : Store.GetAll())
    {
        Count += Record.Status == EUEAssistTaskStatus::Queued ? 1 : 0;
    }
    return Count;
}

FUEAssistRouteDecision FAgentOrchestrator::PreviewRoute(const FUEAssistTaskSpec& Spec) const
{
    return Router.Resolve(Spec, *Providers, OnlineMedia.Get(), LocalImage.Get());
}

FUEAssistTaskSpec FAgentOrchestrator::SpecFromRecord(const FUEAssistTaskRecord& Record) const
{
    FUEAssistTaskSpec Spec;
    Spec.Prompt = Record.Prompt;
    Spec.Engine = Record.Engine;
    Spec.WorkType = Record.WorkType;
    Spec.Route = Record.Route;
    Spec.bPlanOnly = Record.bPlanOnly;
    Spec.ConversationId = Record.ConversationId;
    Spec.Attachments = Record.Attachments;
    return Spec;
}

TArray<FString> FAgentOrchestrator::GetConversationTasks(const FString& ConversationId) const
{
    TArray<FString> Ids;
    if (ConversationId.IsEmpty())
    {
        return Ids;
    }
    for (const FUEAssistTaskRecord& Record : Store.GetAll())
    {
        if (Record.ConversationId == ConversationId)
        {
            Ids.Add(Record.Id);
        }
    }
    return Ids;
}

TArray<FUEAssistTurn> FAgentOrchestrator::BuildHistory(int32 PromptChars) const
{
    TArray<FUEAssistTurn> History;
    if (Run.Spec.ConversationId.IsEmpty())
    {
        return History;
    }
    for (const FUEAssistTaskRecord& Record : Store.GetAll())
    {
        if (Record.ConversationId != Run.Spec.ConversationId || Record.Id == Run.TaskId || Record.Status != EUEAssistTaskStatus::Done || Record.Answer.IsEmpty())
        {
            continue;
        }
        FUEAssistTurn Turn;
        Turn.User = Record.Prompt;
        Turn.Assistant = Record.Answer;
        for (const FString& Path : Record.Attachments)
        {
            FUEAssistAttachment Attachment;
            FString Error;
            if (UEAssist::Attachments::Load(Path, Attachment, Error))
            {
                Turn.Attachments.Add(MoveTemp(Attachment));
            }
            else
            {
                Turn.User += FString::Printf(TEXT("\n[Attached file no longer available: %s]"), *FPaths::GetCleanFilename(Path));
            }
        }
        History.Add(MoveTemp(Turn));
    }

    // Budget: about 40 % of the local context (1.5 characters per context token at ~3.5 characters per token), leaving
    // room for the system prompt and the answer; much more online. The oldest exchanges go first.
    const UUEAssistSettings* Settings = GetDefault<UUEAssistSettings>();
    int32 Budget = Settings->ChatHistoryMaxChars;
    if (Budget <= 0)
    {
        if (Run.Route.Engine == EUEAssistEngine::Online)
        {
            Budget = 400000;
        }
        else
        {
            const int32 Context = Settings->ContextSizeOverride > 0 ? Settings->ContextSizeOverride : UEAssist::Tuning::ProfileContext(Settings->PerformanceProfile);
            Budget = Context * 3 / 2;
        }
    }
    const int32 Dropped = UEAssist::Attachments::TrimHistory(History, FMath::Max(0, Budget - PromptChars));
    if (Dropped > 0)
    {
        FUEAssistRunLogger::Append(FString::Printf(TEXT("%s : %d échange(s) ancien(s) de la conversation non renvoyé(s) (taille du contexte)."), *Run.TaskId, Dropped));
    }
    return History;
}

void FAgentOrchestrator::AddTaskContext(FUEAssistRequest& Request, bool bWithHistory) const
{
    Request.Attachments = Run.Attachments;
    if (bWithHistory)
    {
        int32 PromptChars = Request.Prompt.Len() + Request.SystemInstruction.Len();
        for (const FUEAssistAttachment& Attachment : Request.Attachments)
        {
            PromptChars += Attachment.Kind == EUEAssistAttachmentKind::Text ? Attachment.Text.Len() : UEAssist::Attachments::ImageBudgetChars;
        }
        Request.History = BuildHistory(PromptChars);
    }
}

bool FAgentOrchestrator::MaybeEscalateOnline(const FString& TaskId)
{
    const FUEAssistTaskRecord* Record = Store.Find(TaskId);
    if (!Record || Record->Engine != EUEAssistEngine::Local || !GetDefault<UUEAssistSettings>()->bAutoEscalateOnline
        || !FUEAssistOnlineSession::IsAllowedByProject() || !Providers.IsValid())
    {
        return false;
    }
    FString Why;
    if (!Providers->IsReady(FProviderRegistry::GetOnlineLLMProviderId(), Why))
    {
        FUEAssistRunLogger::Append(FString::Printf(TEXT("%s : escalade en ligne impossible (%s)."), *TaskId, *Why));
        return false;
    }
    const FString NewId = Relaunch(TaskId, EUEAssistEngine::Online);
    FUEAssistRunLogger::Append(FString::Printf(TEXT("%s : échec en local, escalade automatique en ligne -> %s."), *TaskId, *NewId));
    if (FUEAssistTaskRecord* Updated = Store.Find(TaskId))
    {
        Updated->ResultSummary += FString::Printf(TEXT(" Relancée automatiquement en ligne : %s."), *NewId);
        Store.Save();
    }
    return !NewId.IsEmpty();
}

FUEAssistRequest FAgentOrchestrator::MakeRequest(const FString& Prompt, ERole Role) const
{
    FUEAssistRequest Request;
    Request.RequestId = FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphensLower);
    Request.Prompt = Prompt;
    Request.Temperature = GetDefault<UUEAssistSettings>()->Temperature;

    FString Instruction;
    switch (Role)
    {
    case ERole::PlanOnly:
        Request.MaxOutputTokens = 1800;
        Instruction = TEXT("You are the UE Assist architecture and planning agent for an Unreal Engine 5.8 project. Produce a compact, actionable plan: steps, invariants, files and assets involved, acceptance tests. Do not write the final implementation. Never claim that anything was executed in Unreal.");
        break;
    case ERole::Coder:
        Request.MaxOutputTokens = 3200;
        Instruction = TEXT("You are the UE Assist Unreal Engine 5.8 implementation agent. Be precise and implementation-oriented (Unreal C++, Build.cs, Editor Python, Blueprint steps). Preserve stated invariants. Never claim that code was compiled or that Unreal actions were executed: your answer is text that the user will review.");
        break;
    case ERole::TeamCoder:
        Request.MaxOutputTokens = 3200;
        Instruction = TEXT("You are the bounded UE Assist implementation agent. Implement only the supplied authority plan. Do not redesign the architecture or change invariants. Return Unreal C++ or Editor Python as appropriate. Never claim that code was compiled or executed.");
        break;
    case ERole::Actions:
        Request.MaxOutputTokens = 2000;
        Request.Temperature = 0.1f;
        Instruction = Tools.IsValid() ? Tools->BuildPlanInstructions() : FString();
        break;
    case ERole::Python:
        Request.MaxOutputTokens = 2500;
        Request.Temperature = 0.1f;
        Instruction = TEXT(
            "You write Unreal Engine 5.8 Editor Python scripts (module `unreal`) for the current project.\n"
            "Reply with one JSON object only: {\"summary\": \"...\", \"script\": \"...\"}.\n"
            "Rules:\n"
            "- Use APIs that exist in UE 5.8: unreal.get_editor_subsystem(unreal.EditorActorSubsystem), unreal.EditorAssetLibrary, unreal.EditorLevelLibrary is deprecated.\n"
            "- The script runs once, inside one undoable transaction, in the editor world. Keep it short and print() a one-line result.\n"
            "- Distances are in centimeters (1 m = 100). Label created actors with an \"AI_\" prefix.\n"
            "- Never delete or overwrite assets or actors unless the request says so. No network, subprocess, os.system, file deletion or access outside the project.\n"
            "- Write \"summary\" in the user's language; the user reads the script before running it.\n"
            "Verified UE 5.8 calls (exact signatures, use them as written):\n"
            "  actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)\n"
            "  mesh = unreal.EditorAssetLibrary.load_asset('/Engine/BasicShapes/Cube.Cube')   # also Sphere, Cylinder, Cone, Plane\n"
            "  actor = actors.spawn_actor_from_class(unreal.StaticMeshActor, unreal.Vector(x, y, z), unreal.Rotator(0.0, 0.0, 0.0))\n"
            "  actor.static_mesh_component.set_static_mesh(mesh)\n"
            "  actor.set_actor_label('AI_Name')\n"
            "  actor.set_actor_location(unreal.Vector(x, y, z), False, False)   # (location, sweep, teleport)\n"
            "  actor.set_actor_rotation(unreal.Rotator(roll, pitch, yaw), False)   # (rotation, teleport_physics)\n"
            "  actor.set_actor_scale3d(unreal.Vector(1.0, 1.0, 1.0))\n"
            "  actors.get_all_level_actors(), actors.get_selected_level_actors(), actor.get_actor_label(), actor.get_actor_location()");
        break;
    case ERole::Code:
        Request.MaxOutputTokens = 6000;
        Request.Temperature = 0.1f;
        Instruction = TEXT(
            "You are the UE Assist Unreal Engine 5.8 C++ agent. You change project source files through JSON only:\n"
            "{\"action\": \"read\" or \"write\", \"reason\": \"...\", \"paths\": [\"...\"], \"summary\": \"...\", \"files\": [{\"path\": \"...\", \"content\": \"...\"}]}\n"
            "- action \"read\": list in \"paths\" the existing files you need to see (from the source list), \"files\" empty.\n"
            "- action \"write\": \"files\" holds the COMPLETE new content of every file you create or change (no diff, no ellipsis, no placeholder), \"paths\" empty.\n"
            "Rules: only files under the allowed source directories, only .h/.hpp/.cpp/.inl. Never edit Build.cs, Target.cs or .uproject: if a module dependency is missing, say it in \"summary\".\n"
            "Follow Unreal conventions: exported classes use the module API macro (<MODULE>_API), UCLASS/USTRUCT headers include \"<File>.generated.h\" last, include what you use.\n"
            "Keep changes minimal and keep existing public APIs. Write \"summary\" in the user's language: what changes and how to test it.");
        break;
    case ERole::Agent:
        Request.MaxOutputTokens = 3000;
        Request.Temperature = 0.1f;
        Instruction = UEAssist::Agent::BuildInstructions(Run.AgentStepTools, Run.AgentMaxSteps);
        if (!Run.AgentExtraInstructions.IsEmpty())
        {
            Instruction += TEXT("\n") + Run.AgentExtraInstructions;
        }
        break;
    case ERole::Reviewer:
        Request.MaxOutputTokens = 700;
        Request.Temperature = 0.0f;
        Instruction = TEXT(
            "You review a proposal before the user applies it in Unreal Engine 5.8. Reply with JSON only: {\"approve\": true or false, \"issues\": [\"...\"]}.\n"
            "Approve unless there is a blocking problem: the request is not fulfilled, wrong units (centimeters), destructive or out-of-scope changes, "
            "APIs that do not exist in UE 5.8, code that cannot compile, violation of the project rules. Each issue is one short actionable sentence. No style remarks.");
        break;
    default:
        Request.MaxOutputTokens = 1800;
        Instruction = TEXT("You are the UE Assist architecture and planning agent for an Unreal Engine 5.8 project. Give concise, actionable answers and preserve the project constraints. Never claim that Unreal actions were executed: this answer is text only. When useful, list explicit acceptance tests.");
        break;
    }

    // Stable content first (role, rules, tool catalog) so local and online prompt caches can reuse the prefix.
    const FString ProjectContext = FUEAssistProjectMemory::BuildPromptContext();
    Request.SystemInstruction = ProjectContext.IsEmpty() ? Instruction : Instruction + TEXT("\n\n") + ProjectContext;
    return Request;
}

TSharedRef<FJsonObject> FAgentOrchestrator::MakeSchema(EUEAssistProposalKind Kind) const
{
    if (Kind == EUEAssistProposalKind::PythonScript)
    {
        return ObjectSchema({ { TEXT("summary"), TypeSchema(TEXT("string")) }, { TEXT("script"), TypeSchema(TEXT("string")) } });
    }
    TSharedRef<FJsonObject> Action = TypeSchema(TEXT("string"));
    TArray<TSharedPtr<FJsonValue>> ActionValues;
    ActionValues.Add(MakeShared<FJsonValueString>(TEXT("read")));
    ActionValues.Add(MakeShared<FJsonValueString>(TEXT("write")));
    Action->SetArrayField(TEXT("enum"), ActionValues);
    const TSharedRef<FJsonObject> File = ObjectSchema({ { TEXT("path"), TypeSchema(TEXT("string")) }, { TEXT("content"), TypeSchema(TEXT("string")) } });
    return ObjectSchema({
        { TEXT("action"), Action },
        { TEXT("reason"), TypeSchema(TEXT("string")) },
        { TEXT("paths"), ArraySchema(TypeSchema(TEXT("string"))) },
        { TEXT("summary"), TypeSchema(TEXT("string")) },
        { TEXT("files"), ArraySchema(File) } });
}

TSharedRef<FJsonObject> FAgentOrchestrator::MakeReviewSchema()
{
    return ObjectSchema({ { TEXT("approve"), TypeSchema(TEXT("boolean")) }, { TEXT("issues"), ArraySchema(TypeSchema(TEXT("string"))) } });
}

// ---------------------------------------------------------------------------------------------------------------------
// Queue

FString FAgentOrchestrator::Submit(const FUEAssistTaskSpec& Spec, FUEAssistTaskCallback OnFinished, FUEAssistChunkCallback OnChunk, FUEAssistStatusCallback OnStatus)
{
    FUEAssistTaskRecord& Created = Store.Create(Spec.Prompt, Spec.Engine, Spec.WorkType, Spec.Route, Spec.bPlanOnly);
    Created.ConversationId = Spec.ConversationId;
    Created.Attachments = Spec.Attachments;
    const FString Id = Created.Id;
    Store.Save();
    if (OnFinished || OnChunk || OnStatus)
    {
        Callbacks.Add(Id, FTaskCallbacks{ MoveTemp(OnFinished), MoveTemp(OnChunk), MoveTemp(OnStatus) });
    }
    FUEAssistRunLogger::Append(FString::Printf(TEXT("Tâche %s ajoutée à la file (%s, %s)."), *Id, LexToString(Spec.WorkType), LexToString(Spec.Engine)));
    OnQueueChanged.Broadcast();
    SchedulePump();
    return Id;
}

void FAgentOrchestrator::RunTask(const FUEAssistTaskSpec& Spec, FUEAssistChunkCallback OnChunk, FUEAssistStatusCallback OnStatus, FUEAssistTaskCallback OnComplete)
{
    Submit(Spec, MoveTemp(OnComplete), MoveTemp(OnChunk), MoveTemp(OnStatus));
}

void FAgentOrchestrator::SchedulePump()
{
    if (PumpTicker.IsValid())
    {
        return;
    }
    TWeakPtr<FAgentOrchestrator> WeakThis = AsShared();
    PumpTicker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakThis](float)
    {
        if (const TSharedPtr<FAgentOrchestrator> Self = WeakThis.Pin())
        {
            Self->PumpTicker.Reset();
            Self->Pump();
        }
        return false;
    }), 0.0f);
}

void FAgentOrchestrator::Pump()
{
    if (bRunning || IsQueuePaused())
    {
        return;
    }
    if (const FUEAssistTaskRecord* Next = Store.NextQueued())
    {
        StartTask(Next->Id);
    }
}

void FAgentOrchestrator::StartTask(const FString& TaskId)
{
    FUEAssistTaskRecord* Record = Store.Find(TaskId);
    if (!Record)
    {
        return;
    }
    Run = FRunState();
    Run.Id = ++RunCounter;
    Run.TaskId = TaskId;
    Run.Spec = SpecFromRecord(*Record);
    Run.Route = PreviewRoute(Run.Spec);
    Run.Kind = ProposalKindFor(Run.Route.Kind);
    Run.bCorrection = Record->bCorrectionPending && Run.Kind != EUEAssistProposalKind::None;
    CancelReason.Reset();
    FUEAssistRunLogger::Append(FString::Printf(TEXT("%s route kind=%d engine=%s provider=%s media=%s class=%s correction=%s reason=%s"),
        *TaskId, static_cast<int32>(Run.Route.Kind), LexToString(Run.Route.Engine), *Run.Route.ProviderId, *Run.Route.MediaProviderId,
        LexToString(Run.Route.TaskClass), Run.bCorrection ? TEXT("yes") : TEXT("no"), *Run.Route.Reason));

    if (Run.Route.Kind == EUEAssistRouteKind::None)
    {
        FUEAssistTaskResult Result;
        Result.TaskId = TaskId;
        Result.Route = Run.Route;
        Result.Status = Record->bCorrectionPending ? EUEAssistTaskStatus::NeedsUserDecision : EUEAssistTaskStatus::Failed;
        Result.Response.Error = Run.Route.Reason;
        CompleteTask(TaskId, Result.Status, Run.Route.Reason, false, false);
        Broadcast(Result);
        SchedulePump();
        return;
    }

    for (const FString& Path : Run.Spec.Attachments)
    {
        FUEAssistAttachment Attachment;
        FString Error;
        if (!UEAssist::Attachments::Load(Path, Attachment, Error))
        {
            FUEAssistTaskResult Result;
            Result.TaskId = TaskId;
            Result.Route = Run.Route;
            Result.Status = EUEAssistTaskStatus::Failed;
            Result.Response.Error = Error;
            CompleteTask(TaskId, Result.Status, Error, false, false);
            Broadcast(Result);
            SchedulePump();
            return;
        }
        Run.Attachments.Add(MoveTemp(Attachment));
    }

    bRunning = true;
    Record->ProviderId = FCapabilityRouter::CapabilityId(Run.Route);
    Record->bCorrectionPending = false;
    Store.SetStatus(TaskId, EUEAssistTaskStatus::Running);
    OnQueueChanged.Broadcast();

    if (Run.bCorrection)
    {
        // The failure and the last proposal are the whole context of a correction.
        Record = Store.Find(TaskId);
        Run.Feedback = Record->LastError;
        const TSharedPtr<FUEAssistProposal> Previous = GetProposal(TaskId);
        if (Previous.IsValid() && Run.Kind == EUEAssistProposalKind::PythonScript)
        {
            Run.PreviousProposal = Previous->Script;
        }
        else if (Run.Kind == EUEAssistProposalKind::CodeChange)
        {
            // Bounded fix: the files this task wrote plus the files named by the compiler, if they are allowed.
            const TArray<FString>& AllowedDirs = GetDefault<UUEAssistProjectSettings>()->AllowedSourceDirs;
            TArray<FString> Candidates = Record->TouchedFiles;
            for (const FUEAssistDiagnostic& Diagnostic : UEAssist::Diagnostics::Parse(Run.Feedback))
            {
                if (!Diagnostic.File.IsEmpty())
                {
                    Candidates.AddUnique(ProjectRelative(Diagnostic.File));
                }
            }
            for (const FString& Candidate : Candidates)
            {
                FString Relative;
                FString Error;
                if (UEAssist::Files::ValidatePath(Candidate, AllowedDirs, Relative, Error))
                {
                    Run.CorrectionScope.Add(Relative);
                    FString Content;
                    if (Run.ReadFiles.Num() < MaxReadFiles && FFileHelper::LoadFileToString(Content, *FPaths::Combine(ProjectDir(), Relative)))
                    {
                        Run.ReadFiles.Add(Relative, Content);
                    }
                }
            }
            if (Run.CorrectionScope.IsEmpty())
            {
                // No file the model may rewrite (allowed folders changed?): an unbounded correction is not attempted.
                bRunning = false;
                CompleteTask(TaskId, EUEAssistTaskStatus::NeedsUserDecision,
                    TEXT("Correction impossible : aucun fichier de la tâche n'est dans les dossiers de code autorisés. Vérifie les règles du projet, puis relance ou restaure les fichiers."), false);
                return;
            }
        }
    }

    switch (Run.Route.Kind)
    {
    case EUEAssistRouteKind::LocalTeam:
        RunLocalTeam(Run.Id);
        break;
    case EUEAssistRouteKind::ActionPlan:
    case EUEAssistRouteKind::PythonScript:
    case EUEAssistRouteKind::CodeChange:
        Generate(Run.Id);
        break;
    case EUEAssistRouteKind::OnlineMedia:
    case EUEAssistRouteKind::LocalImage:
        RunMedia(Run.Id);
        break;
    case EUEAssistRouteKind::Agent:
        Run.AgentTools = MakeShared<FUEAssistAgentTools>(Tools);
        Run.AgentPolicy = UEAssist::Extensions::GetAgentPolicy();
        if (const FString ModelPath = LocalModelOf(Run.Route.ProviderId); !ModelPath.IsEmpty())
        {
            // The model the agent really runs on (the coder model when one is set), read once for the whole task.
            Run.AgentProfile = UEAssist::ModelProfiles::Get(ModelPath);
        }
        FUEAssistRunLogger::Append(FString::Printf(TEXT("%s : agent, politique « %s », extensions : %s."), *TaskId, *Run.AgentPolicy->GetName(),
            *(UEAssist::Extensions::Describe().IsEmpty() ? FString(TEXT("aucune")) : UEAssist::Extensions::Describe())));
        RunAgentStep(Run.Id);
        break;
    default:
        RunText(Run.Id);
        break;
    }
}

bool FAgentOrchestrator::CancelQueued(const FString& TaskId)
{
    const FUEAssistTaskRecord* Record = Store.Find(TaskId);
    if (!Record || Record->Status != EUEAssistTaskStatus::Queued)
    {
        return false;
    }
    CompleteTask(TaskId, EUEAssistTaskStatus::Cancelled, TEXT("Retirée de la file."), false);
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Model jobs

void FAgentOrchestrator::Emit(uint64 RunId, const FString& Text)
{
    if (!IsCurrent(RunId))
    {
        return;
    }
    if (const FTaskCallbacks* Found = Callbacks.Find(Run.TaskId); Found && Found->OnChunk)
    {
        Found->OnChunk(Text);
    }
    OnTaskChunk.Broadcast(Run.TaskId, Text);
}

void FAgentOrchestrator::SetStatus(uint64 RunId, const FString& Text)
{
    if (!IsCurrent(RunId))
    {
        return;
    }
    if (const FTaskCallbacks* Found = Callbacks.Find(Run.TaskId); Found && Found->OnStatus)
    {
        Found->OnStatus(Text);
    }
    OnTaskStatus.Broadcast(Run.TaskId, Text);
}

void FAgentOrchestrator::RunProvider(uint64 RunId, const FString& ProviderId, const FUEAssistRequest& Request, bool bStreamToUser, TFunction<void(const FUEAssistResponse&)> OnDone)
{
    const TSharedPtr<IUEAssistProvider> Provider = Providers->Find(ProviderId);
    if (!Provider.IsValid())
    {
        FUEAssistResponse Missing;
        Missing.Error = FString::Printf(TEXT("Fournisseur introuvable : %s"), *ProviderId);
        OnDone(Missing);
        return;
    }

    TWeakPtr<FAgentOrchestrator> WeakThis = AsShared();
    Provider->ExecuteAsync(
        Request,
        [WeakThis, RunId, bStreamToUser](const FString& Chunk)
        {
            const TSharedPtr<FAgentOrchestrator> Self = WeakThis.Pin();
            if (Self.IsValid() && bStreamToUser)
            {
                Self->Emit(RunId, Chunk);
            }
        },
        [WeakThis, RunId, ProviderId, Request, OnDone](const FUEAssistResponse& Response)
        {
            FUEAssistRunLogger::LogResponse(ProviderId, Request, Response);
            const TSharedPtr<FAgentOrchestrator> Self = WeakThis.Pin();
            if (Self.IsValid() && Self->IsCurrent(RunId))
            {
                Self->Run.Usage.Accumulate(Response.Usage);
                OnDone(Response);
            }
        });
}

void FAgentOrchestrator::RunText(uint64 RunId)
{
    const bool bCoder = Run.Route.ProviderId == TEXT("local-coder") || Run.Route.TaskClass == EUEAssistTaskClass::Code || Run.Route.TaskClass == EUEAssistTaskClass::Debug;
    const ERole Role = Run.Spec.bPlanOnly ? ERole::PlanOnly : (bCoder ? ERole::Coder : ERole::Director);
    SetStatus(RunId, TEXT("Génération en cours..."));
    FUEAssistRequest Request = MakeRequest(Run.Spec.Prompt, Role);
    AddTaskContext(Request, Run.Spec.WorkType == EUEAssistWorkType::TextCode);
    TWeakPtr<FAgentOrchestrator> WeakThis = AsShared();
    RunProvider(RunId, Run.Route.ProviderId, Request, true, [WeakThis, RunId](const FUEAssistResponse& Response)
    {
        if (const TSharedPtr<FAgentOrchestrator> Self = WeakThis.Pin())
        {
            FUEAssistTaskResult Result;
            Result.Response = Response;
            Self->FinishRun(RunId, MoveTemp(Result), Response.bSuccess ? EUEAssistTaskStatus::Done : EUEAssistTaskStatus::Failed);
        }
    });
}

void FAgentOrchestrator::RunLocalTeam(uint64 RunId)
{
    SetStatus(RunId, TEXT("Équipe locale : planification..."));
    Emit(RunId, TEXT("[ÉQUIPE LOCALE] Planificateur :\n"));

    FUEAssistRequest PlanRequest = MakeRequest(Run.Spec.Prompt, ERole::PlanOnly);
    PlanRequest.MaxOutputTokens = 1600;
    AddTaskContext(PlanRequest, true);

    TWeakPtr<FAgentOrchestrator> WeakThis = AsShared();
    RunProvider(RunId, TEXT("local-director"), PlanRequest, true, [WeakThis, RunId](const FUEAssistResponse& PlanResponse)
    {
        const TSharedPtr<FAgentOrchestrator> Self = WeakThis.Pin();
        if (!Self.IsValid())
        {
            return;
        }
        if (!PlanResponse.bSuccess || Self->Run.Spec.bPlanOnly)
        {
            FUEAssistTaskResult Result;
            Result.Response = PlanResponse;
            Self->FinishRun(RunId, MoveTemp(Result), PlanResponse.bSuccess ? EUEAssistTaskStatus::Done : EUEAssistTaskStatus::Failed);
            return;
        }

        Self->SetStatus(RunId, TEXT("Équipe locale : implémentation..."));
        Self->Emit(RunId, TEXT("\n\n[ÉQUIPE LOCALE] Codeur :\n"));
        FUEAssistRequest CodeRequest = Self->MakeRequest(TEXT("ORIGINAL REQUEST:\n") + Self->Run.Spec.Prompt + TEXT("\n\nAUTHORITY PLAN:\n") + PlanResponse.Text, ERole::TeamCoder);
        Self->AddTaskContext(CodeRequest, false);
        Self->RunProvider(RunId, TEXT("local-coder"), CodeRequest, true, [WeakThis, RunId](const FUEAssistResponse& CodeResponse)
        {
            if (const TSharedPtr<FAgentOrchestrator> Inner = WeakThis.Pin())
            {
                FUEAssistTaskResult Result;
                Result.Response = CodeResponse;
                Inner->FinishRun(RunId, MoveTemp(Result), CodeResponse.bSuccess ? EUEAssistTaskStatus::Done : EUEAssistTaskStatus::Failed);
            }
        });
    });
}

void FAgentOrchestrator::RunMedia(uint64 RunId)
{
    const int32 Seed = FMath::RandRange(0, 999999);
    const FString Prompt = Run.Spec.Prompt;
    FString ImportAs;
    if (OnlineMedia.IsValid())
    {
        if (const FUEAssistMediaProviderDef* Def = OnlineMedia->Find(Run.Route.MediaProviderId))
        {
            ImportAs = Def->ImportAs;
        }
    }

    TWeakPtr<FAgentOrchestrator> WeakThis = AsShared();
    const FUEAssistStatusCallback OnStatus = [WeakThis, RunId](const FString& Text)
    {
        if (const TSharedPtr<FAgentOrchestrator> Self = WeakThis.Pin())
        {
            Self->SetStatus(RunId, Text);
        }
    };
    const FUEAssistMediaCallback OnDone = [WeakThis, RunId, Prompt, ImportAs, Seed](const FUEAssistMediaResult& Media)
    {
        const TSharedPtr<FAgentOrchestrator> Self = WeakThis.Pin();
        if (!Self.IsValid() || !Self->IsCurrent(RunId))
        {
            return;
        }
        FUEAssistTaskResult Result;
        Result.bHasMedia = true;
        Result.Response.bSuccess = Media.bSuccess;
        Result.Response.bCancelled = Media.bCancelled;
        Result.Response.Error = Media.Error;
        Result.Response.ProviderId = Media.Source;
        Result.Response.Model = Media.Model;
        if (Media.bSuccess)
        {
            Result.Import = FUEAssistMediaImporter::Import(Media, Prompt, ImportAs);
            Result.Response.Text = FString::Printf(TEXT("Seed %d\n%s"), Seed, *Result.Import.Message);
        }
        const bool bDone = Media.bSuccess && (Result.Import.bSuccess || Result.Import.bCancelled);
        Self->FinishRun(RunId, MoveTemp(Result), bDone ? EUEAssistTaskStatus::Done : EUEAssistTaskStatus::Failed);
    };

    if (Run.Route.Kind == EUEAssistRouteKind::LocalImage && LocalImage.IsValid())
    {
        SetStatus(RunId, TEXT("Image locale..."));
        LocalImage->GenerateAsync(Prompt, Seed, OnStatus, OnDone);
        return;
    }
    SetStatus(RunId, TEXT("Génération média..."));
    OnlineMedia->GenerateAsync(Run.Route.MediaProviderId, Prompt, Seed, OnStatus, OnDone);
}

// ---------------------------------------------------------------------------------------------------------------------
// Agent

void FAgentOrchestrator::RunAgentStep(uint64 RunId)
{
    if (!IsCurrent(RunId) || !Run.AgentTools.IsValid())
    {
        return;
    }
    // The policy (built-in, or an extension's) chooses the tools shown, extra rules and the step budget.
    FUEAssistAgentContext AgentContext;
    AgentContext.Goal = Run.Spec.Prompt;
    AgentContext.bOnline = Run.Route.Engine == EUEAssistEngine::Online;
    AgentContext.ProviderId = Run.Route.ProviderId;
    // Profile read once when the task started: stable for the whole task (the tool budget cannot change mid-task);
    // what the task teaches is stored when it ends.
    AgentContext.ModelPath = Run.AgentProfile.Path;
    AgentContext.Profile = Run.AgentProfile;
    AgentContext.Steps = &Run.AgentSteps;
    const int32 MaxSteps = FMath::Clamp(Run.AgentPolicy->GetMaxSteps(AgentContext, GetDefault<UUEAssistSettings>()->AgentMaxSteps), 2, 100);
    const TArray<FUEAssistAgentToolSpec> Selected = Run.AgentPolicy->SelectTools(AgentContext, Run.AgentTools->GetSpecs());
    const int32 Available = Run.AgentTools->GetSpecs().Num();
    const int32 ShownBefore = Run.AgentStepTools.IsEmpty() ? Available : Run.AgentStepTools.Num();
    // Only known tools: a policy may narrow the list, never invent tools.
    Run.AgentStepTools = Selected.FilterByPredicate([this](const FUEAssistAgentToolSpec& Spec) { return Run.AgentTools->Find(Spec.Name) != nullptr; });
    if (Run.AgentStepTools.Num() != ShownBefore)
    {
        // The policy narrowed the catalog (weak local model) or added a tool to it: logged only when the set changes.
        FUEAssistRunLogger::Append(FString::Printf(TEXT("%s : agent, %d outil(s) sur %d montré(s) au modèle : %s."), *Run.TaskId, Run.AgentStepTools.Num(), Available,
            *FString::JoinBy(Run.AgentStepTools, TEXT(", "), [](const FUEAssistAgentToolSpec& Spec) { return Spec.Name; })));
    }
    Run.AgentMaxSteps = MaxSteps;
    Run.AgentExtraInstructions = Run.AgentPolicy->GetExtraInstructions(AgentContext);
    const int32 StepNumber = Run.AgentSteps.Num() + 1;
    Run.bAgentFinalOnly = Run.bAgentFinalOnly || StepNumber >= MaxSteps;

    // Same budget as the chat history: the transcript of the earlier steps shares it with the request.
    const UUEAssistSettings* Settings = GetDefault<UUEAssistSettings>();
    const int32 Context = Settings->ContextSizeOverride > 0 ? Settings->ContextSizeOverride : UEAssist::Tuning::ProfileContext(Settings->PerformanceProfile);
    // Room left for the transcript: the context budget minus the instructions (tool catalog), the goal and ~2000
    // characters kept for the answer. Each observation still gets a minimum share (see BuildTranscript).
    const int32 Budget = Run.Route.Engine == EUEAssistEngine::Online ? 200000 : Context * 3 / 2;
    const int32 Instructions = UEAssist::Agent::BuildInstructions(Run.AgentStepTools, MaxSteps).Len() + Run.AgentExtraInstructions.Len();
    FString Prompt = TEXT("USER GOAL:\n") + Run.Spec.Prompt + TEXT("\n\n") + UEAssist::Agent::BuildTranscript(Run.AgentSteps, Budget - Instructions - Run.Spec.Prompt.Len() - 2000);
    if (!Run.Feedback.IsEmpty())
    {
        Prompt += TEXT("YOUR LAST REPLY WAS INVALID: ") + Run.Feedback + TEXT("\n");
    }
    Prompt += Run.bAgentFinalOnly
        ? TEXT("This is the last step: call final_answer now with what was done and what is left.")
        : FString::Printf(TEXT("Step %d of at most %d: choose the next tool call."), StepNumber, MaxSteps);

    FUEAssistRequest Request = MakeRequest(Prompt, ERole::Agent);
    Request.ResponseSchema = UEAssist::Agent::BuildStepSchema(Run.AgentStepTools, Run.bAgentFinalOnly);
    AddTaskContext(Request, true);
    SetStatus(RunId, FString::Printf(TEXT("Agent : étape %d/%d..."), StepNumber, MaxSteps));

    TWeakPtr<FAgentOrchestrator> WeakThis = AsShared();
    RunProvider(RunId, Run.Route.ProviderId, Request, false, [WeakThis, RunId](const FUEAssistResponse& Response)
    {
        if (const TSharedPtr<FAgentOrchestrator> Self = WeakThis.Pin())
        {
            Self->OnAgentResponse(RunId, Response);
        }
    });
}

void FAgentOrchestrator::OnAgentResponse(uint64 RunId, const FUEAssistResponse& Response)
{
    if (!IsCurrent(RunId))
    {
        return;
    }
    Run.LastResponse = Response;
    if (!Response.bSuccess)
    {
        FUEAssistTaskResult Result;
        Result.Response = Response;
        FinishRun(RunId, MoveTemp(Result), EUEAssistTaskStatus::Failed);
        return;
    }

    FUEAssistAgentStep Step;
    FString Error;
    const bool bValidStep = UEAssist::Agent::ParseStep(Response.Text, Step, Error) && (Step.Tool == UEAssist::Agent::FinalTool || Run.AgentTools->Find(Step.Tool) != nullptr);
    if (!Run.AgentProfile.Path.IsEmpty())
    {
        // Format evidence: every answer of a local model is one trial, passed by a valid step with a known tool.
        UEAssist::Reliability::Observe(Run.AgentFormatEvidence, bValidStep);
    }
    if (!bValidStep)
    {
        // Grammar-constrained output rarely fails; one corrected retry, then the task stops cleanly.
        if (Run.FormatRetries++ < MaxFormatRetries)
        {
            Run.Feedback = Error.IsEmpty() ? FString::Printf(TEXT("unknown tool %s"), *Step.Tool) : Error;
            RunAgentStep(RunId);
            return;
        }
        FUEAssistTaskResult Result;
        Result.Response = Response;
        Result.Response.bSuccess = false;
        Result.Response.Error = TEXT("Réponse de l'agent illisible : ") + Error;
        FinishRun(RunId, MoveTemp(Result), EUEAssistTaskStatus::Failed);
        return;
    }
    Run.Feedback.Reset();
    Run.FormatRetries = 0;

    if (Step.Tool == UEAssist::Agent::FinalTool)
    {
        FString Answer;
        Step.Args->TryGetStringField(TEXT("answer"), Answer);
        Emit(RunId, (Run.AgentSteps.Num() > 0 ? TEXT("\n") : TEXT("")) + Answer);
        FUEAssistTaskResult Result;
        Result.Response = Response;
        Result.Response.Text = Answer;
        FUEAssistRunLogger::Append(FString::Printf(TEXT("%s : agent terminé en %d étape(s)."), *Run.TaskId, Run.AgentSteps.Num() + 1));
        FinishRun(RunId, MoveTemp(Result), EUEAssistTaskStatus::Done);
        return;
    }

    const int32 Repeat = UEAssist::Agent::FindRepeat(Run.AgentSteps, Step.Tool, Step.Args);
    if (Repeat != INDEX_NONE)
    {
        // Running the same call again cannot give new information: point back to the earlier result instead.
        Step.bRepeat = true;
        Step.bError = true;
        Step.Observation = FString::Printf(TEXT("Same call as step %d, not run again. Its result: %s. Use it, try something else or call final_answer."),
            Repeat + 1, *UEAssist::Agent::Fit(Run.AgentSteps[Repeat].Observation, 600));
        FinishAgentStep(RunId, MoveTemp(Step), false);
        return;
    }
    Run.ApprovedConfirms.Reset();
    RunAgentTool(RunId, MoveTemp(Step));
}

void FAgentOrchestrator::RunAgentTool(uint64 RunId, FUEAssistAgentStep&& Step, bool bAfterApproval)
{
    if (!IsCurrent(RunId))
    {
        return;
    }
    // Refusals counted before the call: a refusal during it is the user's decision, not the model's error (answers
    // forced by the tests; the panel's answers come through AnswerConfirmation).
    const uint32 RefusalsBefore = UEAssist::GetRefusalCount();
    SetStatus(RunId, FString::Printf(TEXT("Agent : %s..."), *Step.Tool));
    // A successful write is read back by the tools: the verdict ends the observation and stays on the step for the
    // policies and the reliability statistics. It never changes bError (a mismatch is a write that happened).
    FUEAssistVerification Check;
    TOptional<UEAssist::FConfirmRequest> Pending;
    bool bAsked = false;
    TArray<FGuid> Changes;
    {
        // Confirmations are asked in the panel: a tool stops at its question before writing anything. An approval is
        // tied to the level it was given in.
        UEAssist::Undo::FRecorder Recorder;
        UEAssist::FConfirmInPanelScope InPanel(Run.ApprovedConfirms, CurrentLevelName());
        Step.Observation = Run.AgentTools->Execute(Step.Tool, Step.Args, Step.bError, Check);
        Pending = InPanel.GetPending();
        bAsked = InPanel.WasAsked();
        Changes = Recorder.Finish();
    }
    RecordChanges(Run.TaskId, Changes);
    if (!IsCurrent(RunId))
    {
        return;
    }
    if (Pending.IsSet())
    {
        FUEAssistRunLogger::Append(FString::Printf(TEXT("%s : agent %s attend la confirmation de l'utilisateur."), *Run.TaskId, *UEAssist::Agent::DescribeCall(Step.Tool, Step.Args, 200)));
        Emit(RunId, FString::Printf(TEXT("[CONFIRMATION] %s : réponds dans le panneau (Appliquer / Refuser).\n"), *Pending->Title));
        SetStatus(RunId, TEXT("En attente de ta confirmation : ") + Pending->Title);
        Run.PendingStep = MoveTemp(Step);
        Run.PendingConfirm = Pending;
        OnConfirmationRequested.Broadcast(Run.TaskId, Pending->Title);
        return;
    }
    Step.Verdict = Check.Verdict;
    FUEAssistRunLogger::Append(FString::Printf(TEXT("%s : agent %s -> %s%s"), *Run.TaskId, *UEAssist::Agent::DescribeCall(Step.Tool, Step.Args, 200), *Step.Observation.Left(200).Replace(TEXT("\n"), TEXT(" ")),
        Check.Verdict == EUEAssistVerdict::None ? TEXT("") : *FString::Printf(TEXT(" [%s]"), UEAssist::Verify::VerdictName(Check.Verdict))));
    // After an approval, a failure before the tool even reached its question comes from what the user changed while it
    // waited (actor deleted, level closed): it says nothing about the model.
    const bool bChangedMeanwhile = bAfterApproval && Step.bError && !bAsked;
    FinishAgentStep(RunId, MoveTemp(Step), UEAssist::GetRefusalCount() != RefusalsBefore || bChangedMeanwhile);
}

FString FAgentOrchestrator::CurrentLevelName()
{
    const UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
    const ULevel* Level = World ? World->GetCurrentLevel() : nullptr;
    return Level ? Level->GetOutermost()->GetName() : FString();
}

TOptional<UEAssist::FConfirmRequest> FAgentOrchestrator::GetPendingConfirmation() const
{
    return bRunning ? Run.PendingConfirm : TOptional<UEAssist::FConfirmRequest>();
}

void FAgentOrchestrator::AnswerConfirmation(const FString& RequestKey, bool bApprove)
{
    // Only an answer to the request on screen counts: a click meant for a request that was replaced meanwhile (asked
    // again with a new text) is ignored.
    if (!bRunning || !Run.PendingStep.IsSet() || !Run.PendingConfirm.IsSet() || Run.PendingConfirm->Key() != RequestKey)
    {
        return;
    }
    FUEAssistAgentStep Step = MoveTemp(Run.PendingStep.GetValue());
    const UEAssist::FConfirmRequest Asked = Run.PendingConfirm.GetValue();
    Run.PendingStep.Reset();
    Run.PendingConfirm.Reset();
    FUEAssistRunLogger::Append(FString::Printf(TEXT("%s : confirmation %s : %s"), *Run.TaskId, bApprove ? TEXT("acceptée") : TEXT("refusée"), *Asked.Title));
    if (!bApprove)
    {
        // The same observation as a refused dialog: the model is told, the refusal does not count against it.
        Step.bError = true;
        Step.Observation = TEXT("Refused by the user.");
        Step.Verdict = EUEAssistVerdict::None;
        FinishAgentStep(Run.Id, MoveTemp(Step), true);
        return;
    }
    // Approval of this exact request: the tool runs again, validates again and finds it approved. If the level changed
    // meanwhile, its request text changes too and the user is asked again.
    Run.ApprovedConfirms.Add(Asked.Key());
    RunAgentTool(Run.Id, MoveTemp(Step), true);
}

void FAgentOrchestrator::FinishAgentStep(uint64 RunId, FUEAssistAgentStep&& Step, bool bDeclinedByUser)
{
    if (!IsCurrent(RunId))
    {
        return;
    }
    if (!Run.AgentProfile.Path.IsEmpty())
    {
        // Tool evidence: a repeat or an error fails, unless the user refused the call or the level could not be
        // written (Play In Editor, no level, level outside the allowed roots): those say nothing about the model.
        const FUEAssistAgentToolSpec* Spec = Run.AgentTools->Find(Step.Tool);
        FString Why;
        const bool bDeclined = !Step.bRepeat && (bDeclinedByUser
            || (Step.bError && Spec && Spec->bWrites && Tools.IsValid() && !Tools->CheckLevelWriteAccess(Why))
            || (Step.bError && Run.AgentTools->IsForbiddenByRules(Step.Tool)));
        // A read-back decides when one ran (Verified passes, Mismatch fails); otherwise the call's own result does.
        const TOptional<bool> Verified = Step.Verdict == EUEAssistVerdict::Verified ? TOptional<bool>(true)
            : (Step.Verdict == EUEAssistVerdict::Mismatch ? TOptional<bool>(false) : TOptional<bool>());
        const TOptional<bool> Outcome = UEAssist::Reliability::ToolOutcome(Step.bError, Step.bRepeat, bDeclined, Verified);
        if (Outcome.IsSet())
        {
            UEAssist::Reliability::Observe(Run.AgentToolEvidence, Outcome.GetValue());
        }
    }
    Emit(RunId, FString::Printf(TEXT("[%d] %s\n  -> %s\n  <- %s%s\n"), Run.AgentSteps.Num() + 1, *Step.Thought.Left(300), *UEAssist::Agent::DescribeCall(Step.Tool, Step.Args, 200),
        Step.bError ? TEXT("(échec) ") : Step.Verdict == EUEAssistVerdict::Mismatch ? TEXT("(écart) ") : TEXT(""), *UEAssist::Agent::Fit(Step.Observation, 400).Replace(TEXT("\n"), TEXT("\n     "))));

    // Three failures or repeats in a row: the agent is stuck, the next step must answer.
    Run.AgentStrikes = Step.bError ? Run.AgentStrikes + 1 : 0;
    Run.bAgentFinalOnly = Run.bAgentFinalOnly || Run.AgentStrikes >= 3;
    Run.AgentSteps.Add(MoveTemp(Step));
    RunAgentStep(RunId);
}

// ---------------------------------------------------------------------------------------------------------------------
// Proposals

FString FAgentOrchestrator::GenerationProvider() const
{
    // "En ligne + debug local": the online model keeps the design, the local model only fixes compiler errors.
    if (Run.bCorrection && Run.Kind == EUEAssistProposalKind::CodeChange && Run.Route.Engine == EUEAssistEngine::Online
        && GetDefault<UUEAssistSettings>()->bLocalDebugForOnline && Providers.IsValid())
    {
        FString Why;
        if (Providers->IsReady(TEXT("local-coder"), Why))
        {
            return TEXT("local-coder");
        }
    }
    return Run.Route.ProviderId;
}

FString FAgentOrchestrator::BuildGenerationPrompt() const
{
    FString Prompt;
    const FString LevelContext = Tools.IsValid() ? Tools->DescribeLevelContext() : FString();
    switch (Run.Kind)
    {
    case EUEAssistProposalKind::ActionPlan:
        Prompt = TEXT("LEVEL CONTEXT:\n") + LevelContext + TEXT("\n\nUSER REQUEST:\n") + Run.Spec.Prompt;
        break;

    case EUEAssistProposalKind::PythonScript:
        Prompt = TEXT("LEVEL CONTEXT:\n") + LevelContext + TEXT("\n\nUSER REQUEST:\n") + Run.Spec.Prompt;
        if (Run.bCorrection)
        {
            Prompt += TEXT("\n\nYOUR PREVIOUS SCRIPT:\n```python\n") + Run.PreviousProposal + TEXT("\n```\nIT FAILED IN UNREAL WITH:\n") + Tail(Run.Feedback, 3000)
                + TEXT("\nFix the cause and return the complete corrected script. Read the error literally (missing argument, unknown attribute) ")
                + TEXT("and use the verified calls from your instructions; never invent classes or parameters.");
        }
        break;

    case EUEAssistProposalKind::CodeChange:
    {
        const TArray<FString>& AllowedDirs = GetDefault<UUEAssistProjectSettings>()->AllowedSourceDirs;
        Prompt = FString::Printf(TEXT("PROJECT: %s (editor target %s)\nALLOWED SOURCE DIRECTORIES: %s\nSOURCE FILES:\n%s\n\nUSER REQUEST:\n%s"),
            FApp::GetProjectName(), *UEAssist::Build::GetEditorTargetName(), *FString::Join(AllowedDirs, TEXT(", ")),
            *FString::Join(UEAssist::Files::ListSourceFiles(ProjectDir(), AllowedDirs, 150), TEXT("\n")), *Run.Spec.Prompt);
        if (Run.bCorrection)
        {
            TArray<FString> Scope = Run.CorrectionScope.Array();
            Scope.Sort();
            Prompt += TEXT("\n\nBOUNDED FIX: the last build failed. Fix ONLY these compiler errors, without redesigning or changing behaviour.\nYou may only write these files: ")
                + FString::Join(Scope, TEXT(", ")) + TEXT("\nCOMPILER DIAGNOSTICS:\n") + Tail(Run.Feedback, 6000);
        }
        for (const TPair<FString, FString>& File : Run.ReadFiles)
        {
            Prompt += FString::Printf(TEXT("\n\nFILE %s:\n```cpp\n%s\n```"), *File.Key, *File.Value);
        }
        if (Run.bCorrection || Run.ReadRounds >= MaxReadRounds)
        {
            Prompt += TEXT("\n\nAnswer now with action \"write\".");
        }
        else
        {
            Prompt += FString::Printf(TEXT("\n\nIf you need to see existing files, answer action \"read\" with their paths (%d read round(s) left, at most %d files in total). Otherwise answer action \"write\"."),
                MaxReadRounds - Run.ReadRounds, MaxReadFiles);
        }
        break;
    }

    default:
        break;
    }
    return Prompt + Run.Revision;
}

void FAgentOrchestrator::Generate(uint64 RunId)
{
    if (!IsCurrent(RunId))
    {
        return;
    }
    const ERole Role = Run.Kind == EUEAssistProposalKind::ActionPlan ? ERole::Actions
        : (Run.Kind == EUEAssistProposalKind::PythonScript ? ERole::Python : ERole::Code);
    FUEAssistRequest Request = MakeRequest(BuildGenerationPrompt(), Role);
    Request.ResponseSchema = Run.Kind == EUEAssistProposalKind::ActionPlan ? Tools->BuildPlanSchema() : MakeSchema(Run.Kind);
    AddTaskContext(Request, false);

    const FUEAssistTaskRecord* Record = Store.Find(Run.TaskId);
    const int32 Attempt = Record ? Record->Attempts + 1 : 1;
    FString Step;
    if (Run.bCorrection)
    {
        Step = FString::Printf(TEXT("Correction automatique (tentative %d/%d)..."), Attempt, GetDefault<UUEAssistProjectSettings>()->MaxCorrectionAttempts);
    }
    else if (!Run.Revision.IsEmpty())
    {
        Step = Run.bReviewed ? TEXT("Révision après la revue...") : TEXT("Réponse refusée par la validation : nouvelle tentative...");
    }
    else if (Run.ReadRounds > 0)
    {
        Step = FString::Printf(TEXT("Lecture de %d fichier(s), écriture du code..."), Run.ReadFiles.Num());
    }
    else
    {
        Step = Run.Kind == EUEAssistProposalKind::ActionPlan ? TEXT("Génération du plan d'actions...")
            : (Run.Kind == EUEAssistProposalKind::PythonScript ? TEXT("Écriture du script Python...") : TEXT("Analyse du code du projet..."));
    }
    SetStatus(RunId, Step);

    TWeakPtr<FAgentOrchestrator> WeakThis = AsShared();
    RunProvider(RunId, GenerationProvider(), Request, false, [WeakThis, RunId](const FUEAssistResponse& Response)
    {
        if (const TSharedPtr<FAgentOrchestrator> Self = WeakThis.Pin())
        {
            Self->OnGenerated(RunId, Response);
        }
    });
}

bool FAgentOrchestrator::ParseProposal(const FUEAssistResponse& Response, FUEAssistProposal& Out, FString& OutError, bool& bOutNeedsMoreContext)
{
    bOutNeedsMoreContext = false;
    Out.Kind = Run.Kind;
    const FUEAssistTaskRecord* Record = Store.Find(Run.TaskId);
    Out.Attempt = Record ? Record->Attempts + 1 : 1;

    if (Run.Kind == EUEAssistProposalKind::ActionPlan)
    {
        TSharedPtr<FUEAssistActionPlan> Plan = MakeShared<FUEAssistActionPlan>();
        if (!FUEAssistToolRegistry::ParsePlan(Response.Text, *Plan, OutError))
        {
            return false;
        }
        Out.Plan = Plan;
        Out.Summary = Plan->Summary;
        return Tools->ValidatePlan(*Plan, OutError);
    }

    const TSharedPtr<FJsonObject> Json = UEAssist::Json::Parse(UEAssist::Json::ExtractObjectText(Response.Text));
    if (!Json.IsValid())
    {
        OutError = TEXT("La réponse n'est pas un objet JSON valide.");
        return false;
    }
    Json->TryGetStringField(TEXT("summary"), Out.Summary);

    if (Run.Kind == EUEAssistProposalKind::PythonScript)
    {
        FString Script;
        Json->TryGetStringField(TEXT("script"), Script);
        Out.Script = StripFences(Script);
        if (Out.Script.IsEmpty())
        {
            OutError = TEXT("Le champ « script » est vide.");
            return false;
        }
        Out.Warnings = FString::Join(UEAssist::Python::FindRiskyPatterns(Out.Script), TEXT("; "));
        return true;
    }

    // C++ change: read rounds first, then complete files.
    const TArray<FString>& AllowedDirs = GetDefault<UUEAssistProjectSettings>()->AllowedSourceDirs;
    FString Action;
    Json->TryGetStringField(TEXT("action"), Action);
    if (Action == TEXT("read"))
    {
        if (Run.bCorrection || Run.ReadRounds >= MaxReadRounds)
        {
            OutError = TEXT("Plus de lecture possible : réponds avec action \"write\" et le contenu complet des fichiers.");
            return false;
        }
        ++Run.ReadRounds;
        TArray<FString> Refused;
        int32 TotalChars = 0;
        for (const TPair<FString, FString>& File : Run.ReadFiles)
        {
            TotalChars += File.Value.Len();
        }
        const TArray<TSharedPtr<FJsonValue>>* Paths = nullptr;
        int32 Added = 0;
        if (Json->TryGetArrayField(TEXT("paths"), Paths) && Paths)
        {
            for (const TSharedPtr<FJsonValue>& Value : *Paths)
            {
                FString Relative;
                FString Error;
                FString Content;
                const FString Raw = Value.IsValid() ? Value->AsString() : FString();
                if (Run.ReadFiles.Num() >= MaxReadFiles || !UEAssist::Files::ValidatePath(Raw, AllowedDirs, Relative, Error)
                    || !FFileHelper::LoadFileToString(Content, *FPaths::Combine(ProjectDir(), Relative)) || TotalChars + Content.Len() > MaxReadChars)
                {
                    Refused.Add(Raw);
                    continue;
                }
                TotalChars += Content.Len();
                Run.ReadFiles.Add(Relative, Content);
                ++Added;
            }
        }
        if (Added == 0)
        {
            OutError = TEXT("Aucun fichier lisible parmi les chemins demandés (existants, autorisés, taille limitée) : ") + FString::Join(Refused, TEXT(", "));
            return false;
        }
        bOutNeedsMoreContext = true;
        return false;
    }

    const TArray<TSharedPtr<FJsonValue>>* FileValues = nullptr;
    if (Json->TryGetArrayField(TEXT("files"), FileValues) && FileValues)
    {
        for (const TSharedPtr<FJsonValue>& Value : *FileValues)
        {
            const TSharedPtr<FJsonObject> FileJson = Value.IsValid() ? Value->AsObject() : nullptr;
            if (!FileJson.IsValid())
            {
                continue;
            }
            FUEAssistFileChange Change;
            FString RawPath;
            FileJson->TryGetStringField(TEXT("path"), RawPath);
            FileJson->TryGetStringField(TEXT("content"), Change.NewContent);
            if (!UEAssist::Files::ValidatePath(RawPath, AllowedDirs, Change.Path, OutError))
            {
                return false;
            }
            if (Run.bCorrection && !Run.CorrectionScope.IsEmpty() && !Run.CorrectionScope.Contains(Change.Path))
            {
                OutError = FString::Printf(TEXT("Correction bornée : %s est hors du périmètre autorisé (%s)."), *Change.Path, *FString::Join(Run.CorrectionScope.Array(), TEXT(", ")));
                return false;
            }
            if (Change.NewContent.TrimStartAndEnd().IsEmpty())
            {
                OutError = FString::Printf(TEXT("Contenu vide pour %s."), *Change.Path);
                return false;
            }
            Out.Files.RemoveAll([&Change](const FUEAssistFileChange& Existing) { return Existing.Path == Change.Path; });
            Out.Files.Add(Change);
        }
    }
    if (Out.Files.IsEmpty())
    {
        OutError = TEXT("Aucun fichier proposé (action \"write\" avec au moins un fichier complet).");
        return false;
    }
    UEAssist::Files::LoadCurrent(ProjectDir(), Out.Files);
    Out.Files.RemoveAll([](const FUEAssistFileChange& File) { return File.bExisted && File.OldContent.Equals(File.NewContent, ESearchCase::CaseSensitive); });
    if (Out.Files.IsEmpty())
    {
        OutError = TEXT("Les fichiers proposés sont identiques aux fichiers actuels.");
        return false;
    }
    Out.Diff = UEAssist::Files::BuildDiff(Out.Files);
    return true;
}

bool FAgentOrchestrator::RetryGeneration(uint64 RunId, const FString& RawAnswer, const FString& Error)
{
    if (Run.FormatRetries >= MaxFormatRetries || !CancelReason.IsEmpty())
    {
        return false;
    }
    ++Run.FormatRetries;
    FUEAssistRunLogger::Append(FString::Printf(TEXT("%s : réponse refusée, nouvelle tentative : %s"), *Run.TaskId, *Error));
    // Small local models often slip on units, ranges or paths: one bounded retry with the exact error usually fixes it.
    Run.Revision = FString::Printf(TEXT("\n\nYOUR PREVIOUS ANSWER:\n%s\n\nIT WAS REJECTED BY THE VALIDATOR: %s\nReturn the corrected JSON only.%s"),
        *Tail(RawAnswer, 6000), *Error, Run.Kind == EUEAssistProposalKind::ActionPlan ? TEXT(" Distances and sizes are in centimeters (1 m = 100).") : TEXT(""));
    Generate(RunId);
    return true;
}

void FAgentOrchestrator::OnGenerated(uint64 RunId, const FUEAssistResponse& Response)
{
    if (!IsCurrent(RunId))
    {
        return;
    }
    FUEAssistTaskResult Result;
    Result.Response = Response;
    if (!Response.bSuccess)
    {
        FinishRun(RunId, MoveTemp(Result), EUEAssistTaskStatus::Failed);
        return;
    }

    Run.LastResponse = Response;
    TSharedRef<FUEAssistProposal> Proposal = MakeShared<FUEAssistProposal>();
    FString Error;
    bool bNeedsMoreContext = false;
    const bool bParsed = ParseProposal(Response, *Proposal, Error, bNeedsMoreContext);
    if (bNeedsMoreContext)
    {
        Run.Revision.Reset();
        Generate(RunId);
        return;
    }
    if (!bParsed)
    {
        if (RetryGeneration(RunId, Response.Text, Error))
        {
            return;
        }
        Result.Plan = Proposal->Plan;
        Result.PlanError = Error;
        Result.Response.Warning = Error;
        FinishRun(RunId, MoveTemp(Result), Run.bCorrection ? EUEAssistTaskStatus::NeedsUserDecision : EUEAssistTaskStatus::Failed);
        return;
    }

    Run.Revision.Reset();
    if (GetDefault<UUEAssistSettings>()->ReviewMode != EUEAssistReviewMode::None && !Run.bReviewed)
    {
        Review(RunId, Proposal, 0, TArray<FString>());
        return;
    }
    Present(RunId, Proposal);
}

TArray<FString> FAgentOrchestrator::ReviewerProviders() const
{
    const FString Local = TEXT("local-director");
    const FString Online = FProviderRegistry::GetOnlineLLMProviderId();
    FString Why;
    const bool bOnlineReady = FUEAssistOnlineSession::IsAllowedByProject() && Providers->IsReady(Online, Why);
    const bool bLocalReady = Providers->IsReady(Local, Why);

    TArray<FString> Reviewers;
    const FString Primary = Run.Route.Engine == EUEAssistEngine::Online ? Online : Local;
    Reviewers.Add(Primary);
    if (GetDefault<UUEAssistSettings>()->ReviewMode == EUEAssistReviewMode::Double)
    {
        // Second opinion from the other engine when it is available, otherwise a second pass with another focus.
        Reviewers.Add(Primary == Local ? (bOnlineReady ? Online : Local) : (bLocalReady ? Local : Online));
    }
    return Reviewers;
}

void FAgentOrchestrator::Review(uint64 RunId, TSharedRef<FUEAssistProposal> Proposal, int32 ReviewerIndex, TArray<FString> Issues)
{
    if (!IsCurrent(RunId))
    {
        return;
    }
    const TArray<FString> Reviewers = ReviewerProviders();
    if (ReviewerIndex >= Reviewers.Num())
    {
        Run.bReviewed = true;
        if (Issues.IsEmpty())
        {
            // Only reviewers that actually answered count as approvals.
            const int32 Approvals = Reviewers.Num() - Run.ReviewFailures;
            Proposal->bReviewApproved = Approvals > 0;
            Proposal->ReviewNotes = Approvals > 0
                ? FString::Printf(TEXT("approuvé par %d relecteur(s)%s."), Approvals, Run.ReviewFailures > 0 ? *FString::Printf(TEXT(" (%d sans avis exploitable)"), Run.ReviewFailures) : TEXT(""))
                : TEXT("aucun relecteur n'a donné d'avis exploitable (modèle indisponible ou réponse invalide) : proposition non relue.");
            Present(RunId, Proposal);
            return;
        }
        // One revision round with the remarks; the user then sees the revised proposal and the remarks.
        Run.ReviewNotes = FString::Join(Issues, TEXT("\n- "));
        Run.bReviewIssuesLeft = true;
        Run.FormatRetries = 0;
        Run.Revision = TEXT("\n\nYOUR PREVIOUS PROPOSAL:\n") + Tail(Proposal->Describe(Tools.Get()), 8000)
            + TEXT("\n\nREVIEWERS FOUND THESE ISSUES:\n- ") + Run.ReviewNotes + TEXT("\nReturn the complete corrected proposal as JSON.");
        Generate(RunId);
        return;
    }

    SetStatus(RunId, FString::Printf(TEXT("Revue %d/%d (%s)..."), ReviewerIndex + 1, Reviewers.Num(), *Reviewers[ReviewerIndex]));
    const FString Focus = ReviewerIndex == 0
        ? TEXT("Focus: is the request fulfilled correctly (quantities, units, logic)?")
        : TEXT("Focus: safety, project rules and whether every Unreal API used exists in UE 5.8.");
    FUEAssistRequest Request = MakeRequest(FString::Printf(TEXT("USER REQUEST:\n%s\n\nPROPOSAL (%s):\n%s\n\n%s"),
        *Run.Spec.Prompt, FUEAssistProposal::KindName(Proposal->Kind), *Tail(Proposal->Describe(Tools.Get()), 12000), *Focus), ERole::Reviewer);
    Request.ResponseSchema = MakeReviewSchema();

    const FString Reviewer = Reviewers[ReviewerIndex];
    TWeakPtr<FAgentOrchestrator> WeakThis = AsShared();
    RunProvider(RunId, Reviewer, Request, false, [WeakThis, RunId, Proposal, ReviewerIndex, Issues, Reviewer](const FUEAssistResponse& Response)
    {
        const TSharedPtr<FAgentOrchestrator> Self = WeakThis.Pin();
        if (!Self.IsValid())
        {
            return;
        }
        if (Response.bCancelled)
        {
            FUEAssistTaskResult Result;
            Result.Response = Response;
            Self->FinishRun(RunId, MoveTemp(Result), EUEAssistTaskStatus::Cancelled);
            return;
        }
        TArray<FString> Next = Issues;
        const TSharedPtr<FJsonObject> Json = Response.bSuccess ? UEAssist::Json::Parse(UEAssist::Json::ExtractObjectText(Response.Text)) : nullptr;
        bool bApprove = true;
        if (Json.IsValid() && Json->TryGetBoolField(TEXT("approve"), bApprove) && !bApprove)
        {
            const int32 Before = Next.Num();
            const TArray<TSharedPtr<FJsonValue>>* Items = nullptr;
            if (Json->TryGetArrayField(TEXT("issues"), Items) && Items)
            {
                for (const TSharedPtr<FJsonValue>& Item : *Items)
                {
                    if (Item.IsValid() && !Item->AsString().IsEmpty())
                    {
                        Next.Add(FString::Printf(TEXT("[%s] %s"), *Reviewer, *Item->AsString()));
                    }
                }
            }
            if (Next.Num() == Before)
            {
                // A rejection without details is still a rejection.
                Next.Add(FString::Printf(TEXT("[%s] proposition rejetée sans détail : revérifie la demande, les unités et les règles du projet."), *Reviewer));
            }
        }
        else if (!Json.IsValid())
        {
            ++Self->Run.ReviewFailures;
            FUEAssistRunLogger::Append(FString::Printf(TEXT("Relecteur %s sans avis exploitable : %s"), *Reviewer, *Response.Error));
        }
        Self->Review(RunId, Proposal, ReviewerIndex + 1, Next);
    });
}

void FAgentOrchestrator::StoreProposal(const FString& TaskId, const FUEAssistProposal& Proposal, bool bKeepContents)
{
    FUEAssistTaskRecord* Record = Store.Find(TaskId);
    if (!Record)
    {
        return;
    }
    TSharedRef<FJsonObject> Json = Proposal.ToJson();
    if (!bKeepContents)
    {
        for (const TSharedPtr<FJsonValue>& File : Json->GetArrayField(TEXT("files")))
        {
            File->AsObject()->RemoveField(TEXT("content"));
        }
    }
    Record->Proposal = Json;
    Store.Save();
}

void FAgentOrchestrator::Present(uint64 RunId, TSharedRef<FUEAssistProposal> Proposal)
{
    if (Run.bReviewIssuesLeft)
    {
        Proposal->bReviewApproved = false;
        Proposal->ReviewNotes = TEXT("révisé selon la revue (non relu à nouveau). Remarques :\n- ") + Run.ReviewNotes;
    }

    FUEAssistTaskResult Result;
    Result.Proposal = Proposal;
    Result.Plan = Proposal->Plan;
    Result.Response = Run.LastResponse;
    Result.Response.bSuccess = true;
    Result.Response.Error.Reset();
    Result.Response.Text = Proposal->Describe(Tools.Get());

    if (Proposal->Kind == EUEAssistProposalKind::ActionPlan && Proposal->Plan.IsValid() && Proposal->Plan->Actions.IsEmpty())
    {
        // Nothing to apply: the summary explains why.
        FinishRun(RunId, MoveTemp(Result), EUEAssistTaskStatus::Done);
        return;
    }

    const FString TaskId = Run.TaskId;
    Proposals.Add(TaskId, Proposal);
    StoreProposal(TaskId, *Proposal, true);
    // "Libre" rules: corrections of an approved task run without asking again (the task and its first proposal were approved),
    // unless the corrected script contains a risky pattern: those always wait for APPLIQUER.
    const bool bAutoApply = Run.bCorrection && !GetDefault<UUEAssistProjectSettings>()->bConfirmBeforeWrite && Proposal->Warnings.IsEmpty();
    FinishRun(RunId, MoveTemp(Result), EUEAssistTaskStatus::AwaitingApproval);
    if (bAutoApply)
    {
        ApplyProposal(TaskId);
    }
}

TSharedPtr<FUEAssistProposal> FAgentOrchestrator::GetProposal(const FString& TaskId)
{
    if (const TSharedPtr<FUEAssistProposal>* Found = Proposals.Find(TaskId))
    {
        return *Found;
    }
    const FUEAssistTaskRecord* Record = Store.Find(TaskId);
    TSharedPtr<FUEAssistProposal> Proposal = MakeShared<FUEAssistProposal>();
    if (!Record || !FUEAssistProposal::FromJson(Record->Proposal, *Proposal))
    {
        return nullptr;
    }
    if (Proposal->Kind == EUEAssistProposalKind::CodeChange)
    {
        UEAssist::Files::LoadCurrent(ProjectDir(), Proposal->Files);
    }
    Proposals.Add(TaskId, Proposal);
    return Proposal;
}

// ---------------------------------------------------------------------------------------------------------------------
// Execution and correction loop

FUEAssistToolResult FAgentOrchestrator::ApplyProposal(const FString& TaskId)
{
    FUEAssistToolResult Result;
    const FUEAssistTaskRecord* Record = Store.Find(TaskId);
    if (!Record || Record->Status != EUEAssistTaskStatus::AwaitingApproval)
    {
        Result.Message = TEXT("Aucune proposition en attente pour cette tâche.");
        return Result;
    }
    const TSharedPtr<FUEAssistProposal> Proposal = GetProposal(TaskId);
    if (!Proposal.IsValid())
    {
        Result.Message = TEXT("Proposition illisible : relance la tâche.");
        return Result;
    }
    return ExecuteProposal(TaskId, *Proposal);
}

FUEAssistToolResult FAgentOrchestrator::ExecuteProposal(const FString& TaskId, const FUEAssistProposal& Proposal)
{
    FUEAssistToolResult Result;
    const UUEAssistProjectSettings* Rules = GetDefault<UUEAssistProjectSettings>();
    switch (Proposal.Kind)
    {
    case EUEAssistProposalKind::ActionPlan:
    {
        if (!Proposal.Plan.IsValid() || !Tools.IsValid())
        {
            Result.Message = TEXT("Plan absent.");
            return Result;
        }
        // PIE running, no level or level outside the allowed roots: the proposal stays pending, like a Python script.
        const bool bCreatesSandbox = !Proposal.Plan->Actions.IsEmpty() && Proposal.Plan->Actions[0].Tool == TEXT("create_sandbox_level");
        if (!bCreatesSandbox && !Tools->CheckLevelWriteAccess(Result.Message))
        {
            return Result;
        }
        {
            UEAssist::Undo::FRecorder Recorder;
            Result = Tools->ApplyPlan(*Proposal.Plan);
            RecordChanges(TaskId, Recorder.Finish());
        }
        if (Result.bCancelled)
        {
            return Result;
        }
        if (FUEAssistTaskRecord* Record = Store.Find(TaskId))
        {
            ++Record->Attempts;
        }
        CompleteTask(TaskId, Result.bSuccess ? EUEAssistTaskStatus::Done : EUEAssistTaskStatus::Failed, Result.Message, true);
        return Result;
    }

    case EUEAssistProposalKind::PythonScript:
    {
        if (!Rules->bAllowPythonScripts)
        {
            Result.Message = TEXT("Les scripts Python sont désactivés par les règles du projet.");
            return Result;
        }
        if (GEditor && GEditor->PlayWorld != nullptr)
        {
            Result.Message = TEXT("Play In Editor en cours : arrête la session avant d'exécuter le script.");
            return Result;
        }
        FUEAssistTaskRecord* Record = Store.Find(TaskId);
        const int32 Attempt = Record ? ++Record->Attempts : 1;
        Store.Save();
        OnTaskStatus.Broadcast(TaskId, FString::Printf(TEXT("Exécution du script (tentative %d)..."), Attempt));
        FUEAssistPythonResult Python;
        {
            UEAssist::Undo::FRecorder Recorder;
            Python = UEAssist::Python::Run(Proposal.Script, FString::Printf(TEXT("UE Assist : script %s"), *TaskId));
            RecordChanges(TaskId, Recorder.Finish());
        }
        if (Python.bSuccess)
        {
            Result.bSuccess = true;
            Result.Message = FString::Printf(TEXT("Script exécuté (tentative %d, annulable avec Ctrl+Z).%s%s"), Attempt,
                Python.Output.IsEmpty() ? TEXT("") : TEXT("\n"), *Tail(Python.Output.TrimStartAndEnd(), 2000));
            CompleteTask(TaskId, EUEAssistTaskStatus::Done, Result.Message, true);
            return Result;
        }
        Result.Message = TEXT("Le script a échoué :\n") + Tail((Python.Error + TEXT("\n") + Python.Output).TrimStartAndEnd(), 3000);
        if (!Python.bAvailable)
        {
            CompleteTask(TaskId, EUEAssistTaskStatus::Failed, Result.Message, false);
            return Result;
        }
        HandleExecutionFailure(TaskId, Result.Message);
        return Result;
    }

    case EUEAssistProposalKind::CodeChange:
        return ExecuteCode(TaskId, Proposal);

    default:
        Result.Message = TEXT("Rien à appliquer.");
        return Result;
    }
}

FUEAssistToolResult FAgentOrchestrator::ExecuteCode(const FString& TaskId, const FUEAssistProposal& Proposal)
{
    FUEAssistToolResult Result;
    const UUEAssistProjectSettings* Rules = GetDefault<UUEAssistProjectSettings>();
    if (!Rules->bAllowCodeChanges)
    {
        Result.Message = TEXT("Les modifications de code C++ sont désactivées par les règles du projet.");
        return Result;
    }
    // The proposal may come from task_state.json: paths are checked again against the current rules.
    for (const FUEAssistFileChange& File : Proposal.Files)
    {
        FString Relative;
        if (!UEAssist::Files::ValidatePath(File.Path, Rules->AllowedSourceDirs, Relative, Result.Message))
        {
            return Result;
        }
    }

    FUEAssistTaskRecord* Record = Store.Find(TaskId);
    if (!Record)
    {
        return Result;
    }
    const int32 Attempt = ++Record->Attempts;
    const FString Project = ProjectDir();

    FString Error;
    if (!UEAssist::Files::Apply(Project, UEAssist::Files::DefaultBackupRoot(), TaskId, Proposal.Files, Error))
    {
        Result.Message = Error;
        CompleteTask(TaskId, EUEAssistTaskStatus::Failed, Error, false);
        return Result;
    }
    Record = Store.Find(TaskId);
    for (const FUEAssistFileChange& File : Proposal.Files)
    {
        Record->TouchedFiles.AddUnique(File.Path);
    }
    Store.Save();
    FUEAssistRunLogger::Append(FString::Printf(TEXT("%s : %d fichier(s) écrit(s), tentative %d."), *TaskId, Proposal.Files.Num(), Attempt));

    const UUEAssistSettings* Settings = GetDefault<UUEAssistSettings>();
    if (Settings->bUseLiveCoding && UEAssist::Build::IsLiveCodingReady() && UEAssist::Files::OnlyExistingImplementationFiles(Proposal.Files))
    {
        if (Rules->bConfirmCompile && !UEAssist::Confirm(LOCTEXT("LiveCodingTitle", "Compiler avec Live Coding"),
            LOCTEXT("LiveCodingBody", "Les fichiers sont écrits (copie de sauvegarde dans Saved/UE_ASSIST/backups).\n\nCompiler maintenant avec Live Coding ?")))
        {
            Result.bSuccess = true;
            Result.Message = TEXT("Fichiers écrits, compilation non lancée : compile avec Live Coding (Ctrl+Alt+F11) ou restaure les fichiers.");
            CompleteTask(TaskId, EUEAssistTaskStatus::NeedsUserDecision, Result.Message, false);
            return Result;
        }
        OnTaskStatus.Broadcast(TaskId, TEXT("Compilation Live Coding..."));
        const FUEAssistCompileResult Compile = UEAssist::Build::CompileWithLiveCoding();
        if (Compile.Outcome == EUEAssistCompileOutcome::Succeeded)
        {
            Result.bSuccess = true;
            Result.Message = FString::Printf(TEXT("Compilé avec Live Coding (tentative %d)."), Attempt);
            CompleteTask(TaskId, EUEAssistTaskStatus::Done, Result.Message, true);
            return Result;
        }
        if (Compile.Outcome == EUEAssistCompileOutcome::Failed)
        {
            Result.Message = TEXT("Erreurs de compilation :\n") + (Compile.Diagnostics.IsEmpty() ? Tail(Compile.Output, 3000) : Compile.Diagnostics);
            HandleExecutionFailure(TaskId, Result.Message);
            return Result;
        }
        FUEAssistRunLogger::Append(TEXT("Live Coding indisponible pour cette compilation : recompilation hors éditeur."));
    }

    // Headers, new files or no Live Coding: the editor closes, the helper builds and reopens it, the task resumes.
    if (bQuitEditorForBuild)
    {
        const FText Question = FText::Format(LOCTEXT("ExternalBuildBody",
            "Les fichiers sont écrits (copie de sauvegarde dans Saved/UE_ASSIST/backups/{0}).\n\n"
            "Pour compiler {1}, l'éditeur va se fermer (enregistre ton travail quand il le demande), compiler puis se rouvrir et reprendre la tâche.\n\nContinuer ?"),
            FText::FromString(TaskId), FText::FromString(UEAssist::Build::GetEditorTargetName()));
        if (!UEAssist::Confirm(LOCTEXT("ExternalBuildTitle", "Recompiler le projet"), Question))
        {
            Result.bSuccess = true;
            Result.Message = TEXT("Fichiers écrits, compilation non lancée : ferme l'éditeur et recompile, ou restaure les fichiers.");
            CompleteTask(TaskId, EUEAssistTaskStatus::NeedsUserDecision, Result.Message, false);
            return Result;
        }
        // QUIT_EDITOR exits without the usual "save changes?" dialog: ask here, before anything closes.
        if (!FEditorFileUtils::SaveDirtyPackages(true, true, true))
        {
            Result.bSuccess = true;
            Result.Message = TEXT("Fichiers écrits, compilation non lancée (enregistrement annulé) : enregistre ton travail puis relance, ou restaure les fichiers.");
            CompleteTask(TaskId, EUEAssistTaskStatus::NeedsUserDecision, Result.Message, false);
            return Result;
        }
    }
    TArray<FString> ChangedFiles;
    for (const FUEAssistFileChange& File : Proposal.Files)
    {
        ChangedFiles.Add(FPaths::Combine(Project, File.Path));
    }
    if (!UEAssist::Build::LaunchExternalRebuild(TaskId, bRelaunchAfterBuild, FPlatformProcess::GetCurrentProcessId(), ChangedFiles, Error))
    {
        Result.Message = Error;
        CompleteTask(TaskId, EUEAssistTaskStatus::Failed, Error, false);
        return Result;
    }
    Store.SetStatus(TaskId, EUEAssistTaskStatus::AwaitingBuild, FString::Printf(TEXT("Compilation hors éditeur (tentative %d) : journal %s"), Attempt, *UEAssist::Build::GetBuildLogPath(TaskId)));
    FUEAssistTaskResult Update;
    Update.TaskId = TaskId;
    Update.Status = EUEAssistTaskStatus::AwaitingBuild;
    Update.Response.bSuccess = true;
    Update.Response.Text = TEXT("Compilation hors éditeur lancée.");
    OnTaskFinished.Broadcast(Update);
    OnQueueChanged.Broadcast();
    if (bQuitEditorForBuild && GEngine)
    {
        GEngine->DeferredCommands.Add(TEXT("QUIT_EDITOR"));
    }
    Result.bSuccess = true;
    Result.Message = TEXT("Compilation hors éditeur lancée : l'éditeur va se fermer puis se rouvrir.");
    return Result;
}

void FAgentOrchestrator::HandleExecutionFailure(const FString& TaskId, const FString& Error)
{
    FUEAssistTaskRecord* Record = Store.Find(TaskId);
    if (!Record)
    {
        return;
    }
    const int32 MaxAttempts = GetDefault<UUEAssistProjectSettings>()->MaxCorrectionAttempts;
    const bool bCode = Record->WorkType == EUEAssistWorkType::CppCode;
    FUEAssistTaskResult Update;
    Update.TaskId = TaskId;
    Update.Response.Error = Error;
    if (Record->Attempts < MaxAttempts)
    {
        Record->bCorrectionPending = true;
        Record->LastError = Error;
        Store.SetStatus(TaskId, EUEAssistTaskStatus::Queued);
        FUEAssistRunLogger::Append(FString::Printf(TEXT("%s : échec de la tentative %d/%d, correction en file."), *TaskId, Record->Attempts, MaxAttempts));
        Update.Status = EUEAssistTaskStatus::Queued;
        Update.Response.Warning = FString::Printf(TEXT("Tentative %d/%d échouée : correction automatique en file."), Record->Attempts, MaxAttempts);
        OnTaskFinished.Broadcast(Update);
        OnQueueChanged.Broadcast();
        SchedulePump();
        return;
    }
    // Bounded loop: the user decides instead of the model retrying forever.
    CompleteTask(TaskId, EUEAssistTaskStatus::NeedsUserDecision, FString::Printf(TEXT("Échec après %d tentative(s). Dernière erreur :\n%s\n\nOptions : relancer avec le moteur en ligne, reformuler la demande%s."),
        Record->Attempts, *Tail(Error, 1500), bCode ? TEXT(" ou restaurer les fichiers") : TEXT("")), true);
    MaybeEscalateOnline(TaskId);
}

void FAgentOrchestrator::CompleteTask(const FString& TaskId, EUEAssistTaskStatus Status, const FString& Detail, bool bRecordCapability, bool bBroadcast)
{
    FUEAssistTaskRecord* Record = Store.Find(TaskId);
    if (!Record)
    {
        return;
    }
    Record->bCorrectionPending = false;
    if (Status == EUEAssistTaskStatus::Done)
    {
        // A success closes the story of the previous failures.
        Record->LastError.Reset();
    }
    if (bRecordCapability && bRecordCapabilities && (Status == EUEAssistTaskStatus::Done || Status == EUEAssistTaskStatus::Failed || Status == EUEAssistTaskStatus::NeedsUserDecision))
    {
        FUEAssistCapabilityStats::Get().Record(Record->ProviderId, Record->WorkType, Status == EUEAssistTaskStatus::Done, Record->Attempts <= 1);
    }
    // Finished tasks keep paths and diff; full contents stay in the backups.
    if (IsTerminal(Status) && Record->Proposal.IsValid())
    {
        const TArray<TSharedPtr<FJsonValue>>* Files = nullptr;
        if (Record->Proposal->TryGetArrayField(TEXT("files"), Files) && Files)
        {
            for (const TSharedPtr<FJsonValue>& File : *Files)
            {
                File->AsObject()->RemoveField(TEXT("content"));
            }
        }
        Proposals.Remove(TaskId);
    }
    Store.SetStatus(TaskId, Status, Detail);
    FUEAssistRunLogger::Append(FString::Printf(TEXT("%s -> %s : %s"), *TaskId, FUEAssistTaskStore::StatusKey(Status), *Detail.Left(300)));

    if (bBroadcast && (!bRunning || Run.TaskId != TaskId))
    {
        FUEAssistTaskResult Update;
        Update.TaskId = TaskId;
        Update.Status = Status;
        Update.Response.bSuccess = Status == EUEAssistTaskStatus::Done;
        Update.Response.bCancelled = Status == EUEAssistTaskStatus::Cancelled;
        (Update.Response.bSuccess ? Update.Response.Text : Update.Response.Error) = Detail;
        // Also fires the per-task callback (e.g. the wizard's model test removed from the queue).
        Broadcast(Update);
    }
    OnQueueChanged.Broadcast();
    SchedulePump();
}

void FAgentOrchestrator::FinishRun(uint64 RunId, FUEAssistTaskResult&& Result, EUEAssistTaskStatus Status)
{
    if (!IsCurrent(RunId))
    {
        return;
    }
    if (CancelWatchdog.IsValid())
    {
        FTSTicker::RemoveTicker(CancelWatchdog);
        CancelWatchdog.Reset();
    }

    Result.TaskId = Run.TaskId;
    Result.Route = Run.Route;
    if (Result.Response.bCancelled)
    {
        Status = EUEAssistTaskStatus::Cancelled;
        if (!CancelReason.IsEmpty())
        {
            Result.Response.Error = CancelReason;
        }
    }
    Result.Status = Status;
    Result.Response.Usage = Run.Usage;

    // Local agent: what the task's steps taught about the model, stored once (never by test orchestrators). A cancel or
    // a transport failure adds no evidence; the steps answered before it count.
    FUEAssistModelProfile Learned;
    if (bRecordCapabilities && UEAssist::ModelProfiles::RecordRun(Run.AgentProfile, Run.AgentFormatEvidence, Run.AgentToolEvidence, &Learned))
    {
        FUEAssistRunLogger::Append(FString::Printf(TEXT("%s : profil du modèle appris (%d étape(s) réelle(s) en tout) : format %.0f %%, outils %.0f %%, fiabilité agent >= %.0f %%."),
            *Run.TaskId, Learned.RunFormat.Count, Learned.FormatReliability() * 100.0, Learned.ToolReliability() * 100.0, Learned.AgentReliabilityLowerBound() * 100.0));
    }

    if (FUEAssistTaskRecord* Record = Store.Find(Run.TaskId))
    {
        // Anthropic and llama-server report cached prompt tokens apart from input_tokens.
        Record->Tokens += Run.Usage.InputTokens + Run.Usage.OutputTokens + Run.Usage.CacheReadTokens + Run.Usage.CacheWriteTokens;
        Record->CostUsd += Run.Usage.CostUsd;
    }

    const FString TaskId = Run.TaskId;
    const bool bMeasured = Run.Kind != EUEAssistProposalKind::None || Result.bHasMedia;
    const bool bEscalate = Status == EUEAssistTaskStatus::Failed && Run.Kind != EUEAssistProposalKind::None && !Result.Response.bCancelled;
    if (Status == EUEAssistTaskStatus::Done && (Run.Spec.WorkType == EUEAssistWorkType::TextCode || Run.Spec.WorkType == EUEAssistWorkType::Agent) && !Result.bHasMedia)
    {
        if (FUEAssistTaskRecord* Record = Store.Find(TaskId))
        {
            // The next turns of the conversation send this answer back to the model.
            Record->Answer = Result.Response.Text.Left(60000);
        }
    }
    bRunning = false;
    if (Status == EUEAssistTaskStatus::AwaitingApproval)
    {
        Store.SetStatus(TaskId, Status, Result.Proposal.IsValid() ? Result.Proposal->Summary.Left(300) : FString());
        OnQueueChanged.Broadcast();
    }
    else
    {
        FString Detail = Result.Response.bSuccess ? Result.Response.Text.Left(300) : Result.Response.Error;
        if (!Result.PlanError.IsEmpty())
        {
            Detail = Result.PlanError;
        }
        if (Result.bHasMedia && !Result.Import.Message.IsEmpty())
        {
            Detail = Result.Import.Message.Left(600);
        }
        CompleteTask(TaskId, Status, Detail, bMeasured && Status != EUEAssistTaskStatus::Cancelled, false);
    }
    Broadcast(Result);
    if (bEscalate)
    {
        MaybeEscalateOnline(TaskId);
    }
    SchedulePump();
}

void FAgentOrchestrator::Broadcast(const FUEAssistTaskResult& Result)
{
    FTaskCallbacks Found;
    if (Callbacks.RemoveAndCopyValue(Result.TaskId, Found) && Found.OnFinished)
    {
        Found.OnFinished(Result);
    }
    OnTaskFinished.Broadcast(Result);
}

void FAgentOrchestrator::Cancel(const FString& Reason)
{
    if (!bRunning)
    {
        return;
    }
    CancelReason = Reason.IsEmpty() ? TEXT("Annulé.") : Reason;
    FUEAssistRunLogger::Append(TEXT("Annulation : ") + CancelReason);

    const uint64 RunId = Run.Id;
    if (Run.PendingStep.IsSet())
    {
        // Waiting for the user's confirmation: nothing is in flight, the task ends now (its earlier changes stay
        // undoable with DÉFAIRE LA TÂCHE).
        Run.PendingStep.Reset();
        Run.PendingConfirm.Reset();
        FUEAssistTaskResult Result;
        Result.Response.bCancelled = true;
        FinishRun(RunId, MoveTemp(Result), EUEAssistTaskStatus::Cancelled);
        return;
    }
    Providers->CancelAll();
    if (OnlineMedia.IsValid()) { OnlineMedia->Cancel(); }
    if (LocalImage.IsValid()) { LocalImage->Cancel(); }

    // Providers report their own cancellation; this only guarantees the panel never stays busy.
    if (bRunning && !CancelWatchdog.IsValid())
    {
        TWeakPtr<FAgentOrchestrator> WeakThis = AsShared();
        CancelWatchdog = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakThis, RunId](float)
        {
            if (const TSharedPtr<FAgentOrchestrator> Self = WeakThis.Pin())
            {
                Self->CancelWatchdog.Reset();
                FUEAssistTaskResult Result;
                Result.Response.bCancelled = true;
                Self->FinishRun(RunId, MoveTemp(Result), EUEAssistTaskStatus::Cancelled);
            }
            return false;
        }), 5.0f);
    }
}

bool FAgentOrchestrator::RejectProposal(const FString& TaskId)
{
    const FUEAssistTaskRecord* Record = Store.Find(TaskId);
    if (!Record || Record->Status != EUEAssistTaskStatus::AwaitingApproval)
    {
        return false;
    }
    const bool bFilesWritten = Record->TouchedFiles.Num() > 0;
    CompleteTask(TaskId, EUEAssistTaskStatus::Cancelled, bFilesWritten
        ? TEXT("Proposition rejetée. Les fichiers des tentatives précédentes restent en place : bouton Restaurer pour revenir à l'original.")
        : TEXT("Proposition rejetée."), false);
    return true;
}

FUEAssistToolResult FAgentOrchestrator::RestoreFiles(const FString& TaskId)
{
    FUEAssistToolResult Result;
    const FString BackupRoot = UEAssist::Files::DefaultBackupRoot();
    if (!UEAssist::Files::HasBackup(BackupRoot, TaskId))
    {
        Result.Message = TEXT("Aucune copie de sauvegarde pour cette tâche.");
        return Result;
    }
    if (!UEAssist::Confirm(LOCTEXT("RestoreTitle", "Restaurer les fichiers"),
        FText::Format(LOCTEXT("RestoreBody", "Remettre les fichiers de code tels qu'ils étaient avant la tâche {0} ?\nLes fichiers créés par la tâche seront supprimés."), FText::FromString(TaskId))))
    {
        Result.bCancelled = true;
        Result.Message = TEXT("Restauration annulée.");
        return Result;
    }
    FString Message;
    Result.bSuccess = UEAssist::Files::Rollback(ProjectDir(), BackupRoot, TaskId, Message);
    Result.Message = Message + (Result.bSuccess ? TEXT(" Recompile (Live Coding ou redémarrage de l'éditeur) pour revenir au code d'origine.") : TEXT(""));
    if (FUEAssistTaskRecord* Record = Store.Find(TaskId))
    {
        Record->ResultSummary = TEXT("Fichiers restaurés. ") + Message;
        Store.Save();
    }
    FUEAssistRunLogger::Append(FString::Printf(TEXT("%s : restauration : %s"), *TaskId, *Message));
    OnQueueChanged.Broadcast();
    return Result;
}

void FAgentOrchestrator::RecordChanges(const FString& TaskId, const TArray<FGuid>& Transactions)
{
    if (!Transactions.IsEmpty())
    {
        TArray<FGuid>& Changes = TaskChanges.FindOrAdd(TaskId);
        for (const FGuid& Id : Transactions)
        {
            Changes.AddUnique(Id);
        }
    }
}

int32 FAgentOrchestrator::CountUndoableChanges(const FString& TaskId) const
{
    // A running task is still changing the level: it is undone once it ended (or was cancelled). Only a task that can
    // really be undone in one go counts, so the button never shows just to refuse.
    const TArray<FGuid>* Changes = TaskChanges.Find(TaskId);
    if (!Changes || (bRunning && Run.TaskId == TaskId))
    {
        return 0;
    }
    const UEAssist::Undo::FTaskState State = UEAssist::Undo::Inspect(*Changes);
    return State.CanUndoAll() ? State.Applied : 0;
}

FUEAssistToolResult FAgentOrchestrator::UndoTask(const FString& TaskId)
{
    FUEAssistToolResult Result;
    const TArray<FGuid>* Changes = TaskChanges.Find(TaskId);
    if (bRunning && Run.TaskId == TaskId)
    {
        Result.Message = TEXT("La tâche est en cours : arrête-la d'abord (ANNULER), puis défais-la.");
        return Result;
    }
    if (!Changes)
    {
        Result.Message = TEXT("Aucune modification du niveau enregistrée pour cette tâche dans cette session de l'éditeur.");
        return Result;
    }
    Result.bSuccess = UEAssist::Undo::UndoAll(*Changes, Result.Message) > 0;
    FUEAssistRunLogger::Append(FString::Printf(TEXT("%s : défaire la tâche : %s"), *TaskId, *Result.Message));
    OnQueueChanged.Broadcast();
    return Result;
}

FString FAgentOrchestrator::Relaunch(const FString& TaskId, TOptional<EUEAssistEngine> Engine)
{
    const FUEAssistTaskRecord* Record = Store.Find(TaskId);
    if (!Record)
    {
        return FString();
    }
    FUEAssistTaskSpec Spec = SpecFromRecord(*Record);
    if (Engine.IsSet())
    {
        Spec.Engine = Engine.GetValue();
    }
    return Submit(Spec);
}

void FAgentOrchestrator::ResumeAfterRestart()
{
    for (const FString& TaskId : Store.FindIdsWithStatus(EUEAssistTaskStatus::AwaitingBuild))
    {
        FString Diagnostics;
        const FUEAssistTaskRecord* Record = Store.Find(TaskId);
        const int32 Attempts = Record ? Record->Attempts : 0;
        switch (UEAssist::Build::ReadExternalResult(TaskId, Diagnostics))
        {
        case EUEAssistExternalBuild::Succeeded:
            CompleteTask(TaskId, EUEAssistTaskStatus::Done, FString::Printf(TEXT("Compilation réussie (tentative %d)."), Attempts), true);
            break;
        case EUEAssistExternalBuild::Failed:
            HandleExecutionFailure(TaskId, TEXT("Erreurs de compilation :\n") + Diagnostics);
            break;
        case EUEAssistExternalBuild::Skipped:
            CompleteTask(TaskId, EUEAssistTaskStatus::NeedsUserDecision, Diagnostics + TEXT(" Les fichiers sont écrits : recompile ou restaure-les."), false);
            break;
        default:
            CompleteTask(TaskId, EUEAssistTaskStatus::Interrupted, TEXT("Résultat de compilation introuvable (éditeur rouvert avant la fin ?). Recompile puis relance la tâche."), false);
            break;
        }
    }
    OnQueueChanged.Broadcast();
    SchedulePump();
}

FString FAgentOrchestrator::SubmitProposalForTests(const FUEAssistTaskSpec& Spec, const FUEAssistProposal& Proposal)
{
    const FString Id = Store.Create(Spec.Prompt, Spec.Engine, Spec.WorkType, Spec.Route, Spec.bPlanOnly).Id;
    TSharedRef<FUEAssistProposal> Copy = MakeShared<FUEAssistProposal>(Proposal);
    if (Copy->Kind == EUEAssistProposalKind::CodeChange)
    {
        UEAssist::Files::LoadCurrent(ProjectDir(), Copy->Files);
        Copy->Diff = UEAssist::Files::BuildDiff(Copy->Files);
    }
    if (FUEAssistTaskRecord* Record = Store.Find(Id))
    {
        Record->ProviderId = TEXT("tests");
    }
    Proposals.Add(Id, Copy);
    StoreProposal(Id, *Copy, true);
    Store.SetStatus(Id, EUEAssistTaskStatus::AwaitingApproval, Copy->Summary);
    return Id;
}

#undef LOCTEXT_NAMESPACE
