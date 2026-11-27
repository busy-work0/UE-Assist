#pragma once

#include "CoreMinimal.h"
#include "AI/UEAssistProvider.h"

class FLocalLlamaServer;
class FUEAssistResourceGovernor;
class FUEAssistHttpStream;

/** Local model role served by llama-server (OpenAI-compatible chat API). Both roles share one server and, by default, one model. */
class FLocalLlamaProvider final : public IUEAssistProvider, public TSharedFromThis<FLocalLlamaProvider>
{
public:
    enum class ERole : uint8
    {
        Director,
        Coder
    };

    FLocalLlamaProvider(ERole InRole, TSharedRef<FLocalLlamaServer> InServer, TSharedRef<FUEAssistResourceGovernor> InGovernor);

    virtual FString GetProviderId() const override;
    virtual FString GetDisplayName() const override;
    virtual bool IsOnline() const override { return false; }
    virtual bool IsConfigured(FString& OutReason) const override;
    virtual void ExecuteAsync(const FUEAssistRequest& Request, FUEAssistChunkCallback OnChunk, FUEAssistCompletionCallback OnComplete) override;
    virtual void Cancel() override;

    FString ResolveModelPath() const;

private:
    void StartChat(uint64 CallId, const FUEAssistRequest& Request, FUEAssistChunkCallback OnChunk, FUEAssistCompletionCallback OnComplete);
    void Finish(uint64 CallId, FUEAssistResponse&& Response, const FUEAssistCompletionCallback& OnComplete);

    ERole Role;
    TSharedRef<FLocalLlamaServer> Server;
    TSharedRef<FUEAssistResourceGovernor> Governor;
    TSharedPtr<FUEAssistHttpStream> ActiveStream;
    FUEAssistCompletionCallback PendingComplete;
    uint64 ActiveCallId = 0;
    uint64 NextCallId = 0;
    double CallStart = 0.0;
};
