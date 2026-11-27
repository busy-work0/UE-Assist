#include "Runtime/UEAssistOnlineSession.h"

#include "UEAssistSettings.h"

FUEAssistOnlineSession& FUEAssistOnlineSession::Get()
{
    static FUEAssistOnlineSession Session;
    return Session;
}

bool FUEAssistOnlineSession::IsAllowedByProject()
{
    return GetDefault<UUEAssistProjectSettings>()->bAllowOnlineProviders;
}

bool FUEAssistOnlineSession::CanStart(FString& OutReason) const
{
    if (!IsAllowedByProject())
    {
        OutReason = TEXT("Les fournisseurs en ligne sont désactivés par les règles du projet (Paramètres du projet > Plugins > UE Assist - Règles du projet).");
        return false;
    }
    const int32 Cap = GetDefault<UUEAssistSettings>()->MaxOnlineRequestsPerSession;
    if (Requests >= Cap)
    {
        OutReason = FString::Printf(TEXT("Budget de session atteint (%d requêtes en ligne). Augmente la limite dans les réglages ou redémarre l'éditeur."), Cap);
        return false;
    }
    OutReason.Reset();
    return true;
}

FString FUEAssistOnlineSession::Describe() const
{
    if (!IsAllowedByProject())
    {
        return TEXT("En ligne : désactivé (règles du projet)");
    }
    FString Text = FString::Printf(TEXT("En ligne : %d req., %lld tokens"), Requests, Total.InputTokens + Total.OutputTokens);
    if (Total.CostUsd > 0.0)
    {
        Text += FString::Printf(TEXT(", %.3f $"), Total.CostUsd);
    }
    return Text;
}
