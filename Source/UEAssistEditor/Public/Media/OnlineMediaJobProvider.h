#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Dom/JsonObject.h"
#include "UEAssistTypes.h"
#include "Interfaces/IHttpRequest.h"
#include "Media/UEAssistMediaTypes.h"

/** Online media service described by a JSON file (submit, poll, download). Adding or fixing a service needs no recompilation. */
struct FUEAssistMediaProviderDef
{
    FString Id;
    FString DisplayName;
    FString Kind;
    FString BaseUrl;
    FString ApiKeyName;
    FString AuthHeader;
    FString AuthPrefix;
    FString Model;
    FString CostNote;
    FString License;
    FString ImportAs;
    FString Format;
    FString SourceFile;
    TSharedPtr<FJsonObject> Submit;
    TSharedPtr<FJsonObject> Poll;
    TSharedPtr<FJsonObject> Result;
    TSharedPtr<FJsonObject> CancelDef;
    // Optional second job started once the first succeeds (e.g. Meshy "refine" texturing after "preview").
    TSharedPtr<FJsonObject> Followup;
};

class FOnlineMediaJobProvider : public TSharedFromThis<FOnlineMediaJobProvider>
{
public:
    void ReloadDefinitions();
    const TArray<FUEAssistMediaProviderDef>& GetDefinitions() const { return Definitions; }
    const FUEAssistMediaProviderDef* Find(const FString& Id) const;

    bool IsConfigured(const FString& Id, FString& OutReason) const;
    // Asks for confirmation (the job is billed by the provider), then submits, polls and downloads the result.
    void GenerateAsync(const FString& Id, const FString& Prompt, int32 Seed, FUEAssistStatusCallback OnStatus, FUEAssistMediaCallback OnDone);
    void Cancel();
    bool IsBusy() const { return bJobActive; }

    static bool ParseDefinition(const FString& JsonText, FUEAssistMediaProviderDef& Out, FString& OutError);
    // Adds or replaces a definition in memory (automation tests use it to point a provider at a local mock server).
    void AddDefinition(const FUEAssistMediaProviderDef& Definition);

private:
    void Send(const FString& Verb, const FString& Url, const FString& Body, float TimeoutSeconds, TFunction<void(bool, int32, const TArray<uint8>&)> OnResponse);
    FString MakeUrl(const FString& PathTemplate) const;
    // True for the provider's own API (the only place the key is sent), false for download hosts.
    bool IsProviderUrl(const FString& Url) const;
    void SubmitStage(const TSharedPtr<FJsonObject>& StageDef, const FString& Body);
    bool PollTick(float DeltaTime);
    void Download(const FString& Url);
    void FinishJob(FUEAssistMediaResult&& Result);

    TArray<FUEAssistMediaProviderDef> Definitions;

    bool bJobActive = false;
    uint64 JobGeneration = 0;
    FUEAssistMediaProviderDef JobDef;
    FString JobApiKey;
    FString TaskId;
    FString JobPrompt;
    int32 JobSeed = 0;
    bool bFollowupSubmitted = false;
    double JobStart = 0.0;
    FTSTicker::FDelegateHandle PollTicker;
    TSharedPtr<IHttpRequest, ESPMode::ThreadSafe> JobRequest;
    FUEAssistStatusCallback JobStatus;
    FUEAssistMediaCallback JobDone;
};
