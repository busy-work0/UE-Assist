#pragma once

#include "CoreMinimal.h"
#include "UEAssistTypes.h"

class IUEAssistProvider
{
public:
    virtual ~IUEAssistProvider() = default;

    virtual FString GetProviderId() const = 0;
    virtual FString GetDisplayName() const = 0;
    virtual bool IsOnline() const = 0;
    virtual bool IsConfigured(FString& OutReason) const = 0;
    // OnComplete is always called exactly once, on the game thread, including after Cancel().
    virtual void ExecuteAsync(const FUEAssistRequest& Request, FUEAssistChunkCallback OnChunk, FUEAssistCompletionCallback OnComplete) = 0;
    virtual void Cancel() = 0;
};
