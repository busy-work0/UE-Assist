#pragma once

#include "CoreMinimal.h"
#include "Modules/ModuleManager.h"

class FAgentOrchestrator;
class FUEAssistResourceGovernor;
class FUEAssistToolRegistry;
class FLocalLlamaServer;
class FOnlineMediaJobProvider;
class FLocalImageGenerator;
class FProviderRegistry;

struct FUEAssistServices
{
    TSharedPtr<FUEAssistResourceGovernor> Governor;
    TSharedPtr<FLocalLlamaServer> LocalServer;
    TSharedPtr<FOnlineMediaJobProvider> OnlineMedia;
    TSharedPtr<FLocalImageGenerator> LocalImage;
    TSharedPtr<FProviderRegistry> Providers;
    TSharedPtr<FUEAssistToolRegistry> Tools;
    TSharedPtr<FAgentOrchestrator> Orchestrator;
};

class FUEAssistEditorModule : public IModuleInterface
{
public:
    virtual void StartupModule() override;
    virtual void ShutdownModule() override;

    TSharedRef<class SDockTab> SpawnMainTab(const class FSpawnTabArgs& Args);
    const FUEAssistServices& GetServices() const { return Services; }

private:
    void RegisterMenus();
    void OnPostEngineInit();
    void OnPreBeginPIE(bool bIsSimulating);
    void OnEndPIE(bool bIsSimulating);
    void NotifyTaskFinished(const struct FUEAssistTaskResult& Result);
    // An agent step waits for Appliquer / Refuser: the panel may be hidden, a notification links to it.
    void NotifyConfirmation(const FString& TaskId, const FString& Title);

    FUEAssistServices Services;
    FDelegateHandle PreBeginPIEHandle;
    FDelegateHandle EndPIEHandle;
    FDelegateHandle PostEngineInitHandle;
    FDelegateHandle TaskFinishedHandle;
    FDelegateHandle ConfirmationHandle;
    FString ModelToReloadAfterPIE;
};
