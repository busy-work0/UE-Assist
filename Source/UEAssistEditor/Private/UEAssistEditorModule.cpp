#include "UEAssistEditorModule.h"

#include "AI/AgentOrchestrator.h"
#include "AI/LocalLlamaServer.h"
#include "AI/ProviderRegistry.h"
#include "Editor.h"
#include "UEAssistSettings.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Docking/TabManager.h"
#include "Framework/Notifications/NotificationManager.h"
#include "Integration/UEAssistToolsetBridge.h"
#include "Media/LocalImageGenerator.h"
#include "Media/OnlineMediaJobProvider.h"
#include "Misc/App.h"
#include "Misc/CoreDelegates.h"
#include "Runtime/UEAssistCapabilityStats.h"
#include "Runtime/UEAssistResourceGovernor.h"
#include "Runtime/UEAssistRunLogger.h"
#include "Tools/UEAssistToolRegistry.h"
#include "ToolMenus.h"
#include "UI/SUEAssistPanel.h"
#include "UI/SUEAssistWizard.h"
#include "Widgets/Docking/SDockTab.h"
#include "Widgets/Notifications/SNotificationList.h"

#define LOCTEXT_NAMESPACE "UEAssistEditorModule"

static const FName UEAssistTabName(TEXT("UEAssistOrchestrator"));

void FUEAssistEditorModule::StartupModule()
{
    Services.Governor = MakeShared<FUEAssistResourceGovernor>();
    Services.LocalServer = MakeShared<FLocalLlamaServer>();

    Services.OnlineMedia = MakeShared<FOnlineMediaJobProvider>();
    Services.OnlineMedia->ReloadDefinitions();
    Services.Providers = MakeShared<FProviderRegistry>();
    Services.Providers->Initialize(Services.LocalServer.ToSharedRef(), Services.Governor.ToSharedRef());
    Services.Tools = MakeShared<FUEAssistToolRegistry>();
    Services.Orchestrator = MakeShared<FAgentOrchestrator>();
    Services.Orchestrator->Initialize(Services.Providers.ToSharedRef(), Services.Tools, Services.OnlineMedia);
    Services.LocalImage = MakeShared<FLocalImageGenerator>();
    Services.LocalImage->Initialize(Services.LocalServer, Services.Governor);
    Services.Orchestrator->SetLocalImageGenerator(Services.LocalImage);

    FUEAssistRunLogger::Append(TEXT("UE Assist plugin startup."));
    FUEAssistCapabilityStats::Get().Load();
    TaskFinishedHandle = Services.Orchestrator->OnTaskFinished.AddRaw(this, &FUEAssistEditorModule::NotifyTaskFinished);
    ConfirmationHandle = Services.Orchestrator->OnConfirmationRequested.AddRaw(this, &FUEAssistEditorModule::NotifyConfirmation);
    PostEngineInitHandle = FCoreDelegates::GetOnPostEngineInit().AddRaw(this, &FUEAssistEditorModule::OnPostEngineInit);

    FGlobalTabmanager::Get()->RegisterNomadTabSpawner(
        UEAssistTabName,
        FOnSpawnTab::CreateRaw(this, &FUEAssistEditorModule::SpawnMainTab))
        .SetDisplayName(LOCTEXT("TabTitle", "UE Assist"))
        .SetMenuType(ETabSpawnerMenuType::Hidden);

    UToolMenus::RegisterStartupCallback(FSimpleMulticastDelegate::FDelegate::CreateRaw(this, &FUEAssistEditorModule::RegisterMenus));

    PreBeginPIEHandle = FEditorDelegates::PreBeginPIE.AddRaw(this, &FUEAssistEditorModule::OnPreBeginPIE);
    EndPIEHandle = FEditorDelegates::EndPIE.AddRaw(this, &FUEAssistEditorModule::OnEndPIE);
}

void FUEAssistEditorModule::OnPostEngineInit()
{
    // Editor subsystems exist from here: expose the tools to Unreal MCP / AI Assistant and finish builds made while closed.
    UEAssist::ToolsetBridge::Register(Services.Tools);
    if (Services.Orchestrator.IsValid())
    {
        Services.Orchestrator->ResumeAfterRestart();
    }
    if (SUEAssistWizard::ShouldOpenAtStartup())
    {
        SUEAssistWizard::Open(Services.Orchestrator);
    }
}

void FUEAssistEditorModule::NotifyTaskFinished(const FUEAssistTaskResult& Result)
{
    if (!FSlateApplication::IsInitialized() || FApp::IsUnattended() || GIsAutomationTesting)
    {
        return;
    }
    const bool bSuccess = Result.Status == EUEAssistTaskStatus::Done;
    const bool bNeedsUser = Result.Status == EUEAssistTaskStatus::AwaitingApproval || Result.Status == EUEAssistTaskStatus::NeedsUserDecision;
    if (!bSuccess && !bNeedsUser && Result.Status != EUEAssistTaskStatus::Failed)
    {
        return;
    }
    FNotificationInfo Info(FText::FromString(FString::Printf(TEXT("UE Assist : %s %s"), *Result.TaskId, FUEAssistTaskStore::StatusLabel(Result.Status))));
    Info.ExpireDuration = bNeedsUser ? 8.0f : 4.0f;
    Info.bUseSuccessFailIcons = true;
    Info.Hyperlink = FSimpleDelegate::CreateLambda([]() { FGlobalTabmanager::Get()->TryInvokeTab(UEAssistTabName); });
    Info.HyperlinkText = LOCTEXT("OpenPanel", "Ouvrir le panneau");
    if (const TSharedPtr<SNotificationItem> Item = FSlateNotificationManager::Get().AddNotification(Info))
    {
        Item->SetCompletionState(bSuccess ? SNotificationItem::CS_Success : (bNeedsUser ? SNotificationItem::CS_Pending : SNotificationItem::CS_Fail));
    }
}

void FUEAssistEditorModule::NotifyConfirmation(const FString& TaskId, const FString& Title)
{
    if (!FSlateApplication::IsInitialized() || FApp::IsUnattended() || GIsAutomationTesting)
    {
        return;
    }
    FNotificationInfo Info(FText::FromString(FString::Printf(TEXT("UE Assist (%s) attend ta confirmation : %s"), *TaskId, *Title)));
    Info.ExpireDuration = 8.0f;
    Info.Hyperlink = FSimpleDelegate::CreateLambda([]() { FGlobalTabmanager::Get()->TryInvokeTab(UEAssistTabName); });
    Info.HyperlinkText = LOCTEXT("OpenPanel", "Ouvrir le panneau");
    if (const TSharedPtr<SNotificationItem> Item = FSlateNotificationManager::Get().AddNotification(Info))
    {
        Item->SetCompletionState(SNotificationItem::CS_Pending);
    }
}

void FUEAssistEditorModule::ShutdownModule()
{
    FCoreDelegates::GetOnPostEngineInit().Remove(PostEngineInitHandle);
    UEAssist::ToolsetBridge::Unregister();
    if (Services.Orchestrator.IsValid())
    {
        Services.Orchestrator->OnTaskFinished.Remove(TaskFinishedHandle);
        Services.Orchestrator->OnConfirmationRequested.Remove(ConfirmationHandle);
    }
    FEditorDelegates::PreBeginPIE.Remove(PreBeginPIEHandle);
    FEditorDelegates::EndPIE.Remove(EndPIEHandle);
    UToolMenus::UnRegisterStartupCallback(this);
    UToolMenus::UnregisterOwner(this);
    if (FSlateApplication::IsInitialized())
    {
        FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(UEAssistTabName);
    }

    if (Services.Orchestrator.IsValid())
    {
        Services.Orchestrator->Shutdown();
    }

    if (Services.OnlineMedia.IsValid())
    {
        Services.OnlineMedia->Cancel();
    }
    if (Services.LocalImage.IsValid())
    {
        Services.LocalImage->Shutdown();
    }
    if (Services.Providers.IsValid())
    {
        Services.Providers->Shutdown();
    }
    // Waits for hardware probing and stops llama-server unless the user keeps it running between sessions.
    if (Services.LocalServer.IsValid())
    {
        Services.LocalServer->Shutdown();
    }
    Services = FUEAssistServices();
}

TSharedRef<SDockTab> FUEAssistEditorModule::SpawnMainTab(const FSpawnTabArgs& Args)
{
    return SNew(SDockTab)
        .TabRole(ETabRole::NomadTab)
        [
            SNew(SUEAssistPanel)
            .Orchestrator(Services.Orchestrator)
            .ToolRegistry(Services.Tools)
            .LocalServer(Services.LocalServer)
            .OnlineMedia(Services.OnlineMedia)
        ];
}

void FUEAssistEditorModule::RegisterMenus()
{
    FToolMenuOwnerScoped OwnerScoped(this);

    UToolMenu* Menu = UToolMenus::Get()->ExtendMenu(TEXT("LevelEditor.MainMenu.Tools"));
    FToolMenuSection& Section = Menu->FindOrAddSection(TEXT("UEAssist"));
    Section.AddMenuEntry(
        TEXT("OpenUEAssist"),
        LOCTEXT("MenuEntry", "UE Assist"),
        LOCTEXT("MenuTip", "Ouvrir le panneau UE Assist."),
        FSlateIcon(),
        FUIAction(FExecuteAction::CreateLambda([]()
        {
            FGlobalTabmanager::Get()->TryInvokeTab(UEAssistTabName);
        })));
}

void FUEAssistEditorModule::OnPreBeginPIE(bool)
{
    if (!Services.Governor.IsValid() || !Services.LocalServer.IsValid())
    {
        return;
    }
    Services.Governor->SetPlayInEditorActive(true);
    if (Services.LocalImage.IsValid() && Services.LocalImage->IsBusy() && Services.Orchestrator.IsValid())
    {
        Services.Orchestrator->Cancel(TEXT("Interrompu : Play In Editor a besoin de la VRAM."));
    }

    if (!GetDefault<UUEAssistSettings>()->bUnloadModelDuringPIE || !Services.LocalServer->IsActive())
    {
        return;
    }
    // Play In Editor has unpredictable VRAM peaks: unload the local model and reload it afterwards.
    ModelToReloadAfterPIE = Services.LocalServer->GetStatus().State == EUEAssistServerState::Ready ? Services.LocalServer->GetStatus().ModelPath : FString();
    if (Services.Orchestrator.IsValid() && Services.Orchestrator->IsUsingLocalModel())
    {
        Services.Orchestrator->Cancel(TEXT("Interrompu : Play In Editor a besoin de la VRAM."));
    }
    Services.LocalServer->Stop(TEXT("Play In Editor : modèle local déchargé pour libérer la VRAM."));
}

void FUEAssistEditorModule::OnEndPIE(bool)
{
    if (Services.Governor.IsValid())
    {
        Services.Governor->SetPlayInEditorActive(false);
    }
    if (!ModelToReloadAfterPIE.IsEmpty() && Services.LocalServer.IsValid())
    {
        // The GGUF is still in the OS file cache, so this reload is much faster than the first one.
        Services.LocalServer->EnsureReady(ModelToReloadAfterPIE, nullptr);
    }
    ModelToReloadAfterPIE.Reset();
}

#undef LOCTEXT_NAMESPACE

IMPLEMENT_MODULE(FUEAssistEditorModule, UEAssistEditor)
