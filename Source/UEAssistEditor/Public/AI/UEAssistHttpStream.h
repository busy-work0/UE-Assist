#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "UEAssistTypes.h"
#include "Interfaces/IHttpRequest.h"

enum class EUEAssistStreamDialect : uint8
{
    OpenAI,
    Anthropic
};

struct FUEAssistStreamRequest
{
    FString Url;
    TMap<FString, FString> Headers;
    FString Body;
    float TimeoutSeconds = 600.0f;
    float ActivityTimeoutSeconds = 300.0f;
    EUEAssistStreamDialect Dialect = EUEAssistStreamDialect::OpenAI;
    FString ProviderId;
    FString Model;
};

/**
 * One streaming chat call (Server-Sent Events). Bytes arrive on the HTTP thread and are decoded there;
 * text is forwarded to the game thread by a 50 ms ticker, and the completion callback always runs last, exactly once.
 */
class UEASSISTEDITOR_API FUEAssistHttpStream : public TSharedFromThis<FUEAssistHttpStream>
{
public:
    using FDone = TFunction<void(FUEAssistResponse&&)>;

    static TSharedRef<FUEAssistHttpStream> Start(const FUEAssistStreamRequest& Request, FUEAssistChunkCallback OnChunk, FDone OnDone);

    void Cancel();
    bool IsFinished() const { return bFinished; }

    struct FShared;

private:
    void Begin(const FUEAssistStreamRequest& Request);
    void FlushPending();
    void Complete(FHttpResponsePtr Response, bool bConnected);
    void FinishWith(FUEAssistResponse&& Response);

    TSharedPtr<FShared, ESPMode::ThreadSafe> Shared;
    TSharedPtr<IHttpRequest, ESPMode::ThreadSafe> HttpRequest;
    FTSTicker::FDelegateHandle Ticker;
    FUEAssistChunkCallback OnChunk;
    FDone OnDone;
    FString ProviderId;
    FString Model;
    double StartTime = 0.0;
    bool bCancelled = false;
    bool bFinished = false;
};
