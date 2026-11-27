#include "Runtime/UEAssistResourceGovernor.h"

bool FUEAssistResourceGovernor::TryAcquire(EUEAssistGpuClient Client, FString& OutReason)
{
    if (Owner != EUEAssistGpuClient::None && Owner != Client)
    {
        OutReason = FString::Printf(TEXT("Le GPU est déjà utilisé par %s. Attends la fin ou annule."), *Describe(Owner));
        return false;
    }
    Owner = Client;
    ++RefCount;
    OutReason.Reset();
    return true;
}

void FUEAssistResourceGovernor::Release(EUEAssistGpuClient Client)
{
    if (Owner != Client || RefCount <= 0)
    {
        return;
    }
    if (--RefCount == 0)
    {
        Owner = EUEAssistGpuClient::None;
    }
}

FString FUEAssistResourceGovernor::Describe(EUEAssistGpuClient Client)
{
    switch (Client)
    {
    case EUEAssistGpuClient::LocalLLM: return TEXT("le modèle local");
    case EUEAssistGpuClient::LocalImage: return TEXT("la génération d'image locale");
    default: return TEXT("personne");
    }
}
