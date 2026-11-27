#include "AI/ProviderRegistry.h"

#include "AI/LocalLlamaProvider.h"
#include "AI/LocalLlamaServer.h"
#include "AI/OnlineLLMProvider.h"
#include "UEAssistSettings.h"
#include "Runtime/UEAssistResourceGovernor.h"

void FProviderRegistry::Initialize(TSharedRef<FLocalLlamaServer> Server, TSharedRef<FUEAssistResourceGovernor> Governor)
{
    Providers.Reset();
    Providers.Add(TEXT("local-director"), MakeShared<FLocalLlamaProvider>(FLocalLlamaProvider::ERole::Director, Server, Governor));
    Providers.Add(TEXT("local-coder"), MakeShared<FLocalLlamaProvider>(FLocalLlamaProvider::ERole::Coder, Server, Governor));
    Providers.Add(TEXT("online-anthropic"), MakeShared<FOnlineLLMProvider>(FOnlineLLMProvider::EKind::Anthropic));
    Providers.Add(TEXT("online-openai"), MakeShared<FOnlineLLMProvider>(FOnlineLLMProvider::EKind::OpenAICompatible));
}

void FProviderRegistry::Shutdown()
{
    CancelAll();
    Providers.Reset();
}

TSharedPtr<IUEAssistProvider> FProviderRegistry::Find(const FString& ProviderId) const
{
    if (const TSharedPtr<IUEAssistProvider>* Found = Providers.Find(ProviderId))
    {
        return *Found;
    }
    return nullptr;
}

bool FProviderRegistry::IsReady(const FString& ProviderId, FString& OutReason) const
{
    const TSharedPtr<IUEAssistProvider> Provider = Find(ProviderId);
    if (!Provider.IsValid())
    {
        OutReason = FString::Printf(TEXT("Fournisseur inconnu : %s"), *ProviderId);
        return false;
    }
    return Provider->IsConfigured(OutReason);
}

void FProviderRegistry::CancelAll()
{
    for (const TPair<FString, TSharedPtr<IUEAssistProvider>>& Pair : Providers)
    {
        if (Pair.Value.IsValid())
        {
            Pair.Value->Cancel();
        }
    }
}

FString FProviderRegistry::GetOnlineLLMProviderId()
{
    return GetDefault<UUEAssistSettings>()->OnlineLLM == EUEAssistOnlineLLM::Anthropic ? TEXT("online-anthropic") : TEXT("online-openai");
}
