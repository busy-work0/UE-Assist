#pragma once

#include "CoreMinimal.h"
#include "AI/UEAssistProvider.h"

class FUEAssistHttpStream;
struct FUEAssistStreamRequest;

/**
 * Optional online LLM: Anthropic Messages API or any OpenAI-compatible Chat Completions endpoint.
 * Blocked unless the project rules allow online providers; keys come from the environment or the OS credential store.
 */
class FOnlineLLMProvider final : public IUEAssistProvider, public TSharedFromThis<FOnlineLLMProvider>
{
public:
    enum class EKind : uint8
    {
        Anthropic,
        OpenAICompatible
    };

    explicit FOnlineLLMProvider(EKind InKind) : Kind(InKind) {}

    virtual FString GetProviderId() const override;
    virtual FString GetDisplayName() const override;
    virtual bool IsOnline() const override { return true; }
    virtual bool IsConfigured(FString& OutReason) const override;
    virtual void ExecuteAsync(const FUEAssistRequest& Request, FUEAssistChunkCallback OnChunk, FUEAssistCompletionCallback OnComplete) override;
    virtual void Cancel() override;

    static bool UsesServerSideFallback(const FString& Model);

private:
    bool BuildStreamRequest(const FUEAssistRequest& Request, FUEAssistStreamRequest& Out, FString& OutError) const;
    void ApplyCost(FUEAssistUsage& Usage) const;

    EKind Kind;
    TSharedPtr<FUEAssistHttpStream> ActiveStream;
    bool bBusy = false;
};
