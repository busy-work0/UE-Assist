#pragma once

#include "CoreMinimal.h"
#include "AI/UEAssistProvider.h"

class FLocalLlamaServer;
class FUEAssistResourceGovernor;

class FProviderRegistry
{
public:
    void Initialize(TSharedRef<FLocalLlamaServer> Server, TSharedRef<FUEAssistResourceGovernor> Governor);
    void Shutdown();

    TSharedPtr<IUEAssistProvider> Find(const FString& ProviderId) const;
    bool IsReady(const FString& ProviderId, FString& OutReason) const;
    void CancelAll();

    // Provider id of the online LLM selected in the settings.
    static FString GetOnlineLLMProviderId();

private:
    TMap<FString, TSharedPtr<IUEAssistProvider>> Providers;
};
