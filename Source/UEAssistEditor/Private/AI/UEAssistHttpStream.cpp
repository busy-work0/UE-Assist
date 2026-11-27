#include "AI/UEAssistHttpStream.h"

#include "Core/UEAssistJson.h"
#include "Core/UEAssistSse.h"
#include "HttpModule.h"
#include "Interfaces/IHttpResponse.h"
#include "Misc/ScopeLock.h"

namespace
{
    constexpr int32 MaxRawBytes = 1024 * 1024;

    int64 GetInt(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
    {
        int64 Value = 0;
        if (Object.IsValid())
        {
            Object->TryGetNumberField(Field, Value);
        }
        return Value;
    }

    TSharedPtr<FJsonObject> GetObject(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
    {
        const TSharedPtr<FJsonObject>* Found = nullptr;
        if (Object.IsValid() && Object->TryGetObjectField(Field, Found) && Found)
        {
            return *Found;
        }
        return nullptr;
    }

    FString GetString(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
    {
        FString Value;
        if (Object.IsValid())
        {
            Object->TryGetStringField(Field, Value);
        }
        return Value;
    }
}

struct FUEAssistHttpStream::FShared
{
    FCriticalSection Lock;
    FUEAssistSseParser Parser;
    EUEAssistStreamDialect Dialect = EUEAssistStreamDialect::OpenAI;
    TArray<uint8> RawHead;
    FString PendingText;
    FString FullText;
    FString StreamError;
    FString StopReason;
    FString ServedModel;
    FUEAssistUsage Usage;
    double TokensPerSecond = 0.0;
    int32 DraftTokens = 0;
    int32 DraftAcceptedTokens = 0;
    int32 ReasoningChars = 0;
    bool bSawEvent = false;

    void AppendText(const FString& Text)
    {
        PendingText += Text;
        FullText += Text;
    }

    // Reasoning is not part of the answer; the user only sees that the model is thinking.
    void AppendReasoning(const FString& Text)
    {
        if (ReasoningChars == 0 && !Text.IsEmpty())
        {
            PendingText += TEXT("[le modèle réfléchit...]\n");
        }
        ReasoningChars += Text.Len();
    }

    void HandleEvent(const FString& Data)
    {
        if (Data == TEXT("[DONE]"))
        {
            bSawEvent = true;
            return;
        }
        const TSharedPtr<FJsonObject> Root = UEAssist::Json::Parse(Data);
        if (!Root.IsValid())
        {
            return;
        }
        bSawEvent = true;
        if (Dialect == EUEAssistStreamDialect::Anthropic)
        {
            HandleAnthropic(Root);
        }
        else
        {
            HandleOpenAI(Root);
        }
    }

    void HandleOpenAI(const TSharedPtr<FJsonObject>& Root)
    {
        if (const TSharedPtr<FJsonObject> Error = GetObject(Root, TEXT("error")))
        {
            StreamError = GetString(Error, TEXT("message"));
            return;
        }

        const FString ModelName = GetString(Root, TEXT("model"));
        if (!ModelName.IsEmpty())
        {
            ServedModel = ModelName;
        }

        const TArray<TSharedPtr<FJsonValue>>* Choices = nullptr;
        if (Root->TryGetArrayField(TEXT("choices"), Choices) && Choices && Choices->Num() > 0)
        {
            const TSharedPtr<FJsonObject> Choice = (*Choices)[0]->AsObject();
            if (const TSharedPtr<FJsonObject> Delta = GetObject(Choice, TEXT("delta")))
            {
                FString Content;
                if (Delta->TryGetStringField(TEXT("content"), Content))
                {
                    AppendText(Content);
                }
                FString Reasoning;
                if (Delta->TryGetStringField(TEXT("reasoning_content"), Reasoning))
                {
                    AppendReasoning(Reasoning);
                }
            }
            const FString Finish = GetString(Choice, TEXT("finish_reason"));
            if (!Finish.IsEmpty())
            {
                StopReason = Finish;
            }
        }

        if (const TSharedPtr<FJsonObject> UsageObject = GetObject(Root, TEXT("usage")))
        {
            Usage.InputTokens = GetInt(UsageObject, TEXT("prompt_tokens"));
            Usage.OutputTokens = GetInt(UsageObject, TEXT("completion_tokens"));
            Usage.CacheReadTokens = GetInt(GetObject(UsageObject, TEXT("prompt_tokens_details")), TEXT("cached_tokens"));
        }
        if (const TSharedPtr<FJsonObject> Timings = GetObject(Root, TEXT("timings")))
        {
            double PerSecond = 0.0;
            if (Timings->TryGetNumberField(TEXT("predicted_per_second"), PerSecond))
            {
                TokensPerSecond = PerSecond;
            }
            // Speculative decoding: tokens drafted and accepted for this answer (absent without a draft model).
            int64 Drafted = 0;
            if (Timings->TryGetNumberField(TEXT("draft_n"), Drafted))
            {
                DraftTokens = static_cast<int32>(Drafted);
                DraftAcceptedTokens = static_cast<int32>(GetInt(Timings, TEXT("draft_n_accepted")));
            }
            // llama-server reports token counts in its timings rather than in an OpenAI "usage" block.
            if (Usage.InputTokens == 0 && Usage.OutputTokens == 0)
            {
                Usage.InputTokens = GetInt(Timings, TEXT("prompt_n"));
                Usage.OutputTokens = GetInt(Timings, TEXT("predicted_n"));
                Usage.CacheReadTokens = GetInt(Timings, TEXT("cache_n"));
            }
        }
    }

    void HandleAnthropic(const TSharedPtr<FJsonObject>& Root)
    {
        const FString Type = GetString(Root, TEXT("type"));
        if (Type == TEXT("message_start"))
        {
            const TSharedPtr<FJsonObject> Message = GetObject(Root, TEXT("message"));
            const FString ModelName = GetString(Message, TEXT("model"));
            if (!ModelName.IsEmpty())
            {
                ServedModel = ModelName;
            }
            const TSharedPtr<FJsonObject> UsageObject = GetObject(Message, TEXT("usage"));
            Usage.InputTokens = GetInt(UsageObject, TEXT("input_tokens"));
            Usage.CacheWriteTokens = GetInt(UsageObject, TEXT("cache_creation_input_tokens"));
            Usage.CacheReadTokens = GetInt(UsageObject, TEXT("cache_read_input_tokens"));
            Usage.OutputTokens = GetInt(UsageObject, TEXT("output_tokens"));
        }
        else if (Type == TEXT("content_block_delta"))
        {
            const TSharedPtr<FJsonObject> Delta = GetObject(Root, TEXT("delta"));
            const FString DeltaType = GetString(Delta, TEXT("type"));
            if (DeltaType == TEXT("text_delta"))
            {
                AppendText(GetString(Delta, TEXT("text")));
            }
            else if (DeltaType == TEXT("thinking_delta"))
            {
                AppendReasoning(GetString(Delta, TEXT("thinking")));
            }
        }
        else if (Type == TEXT("message_delta"))
        {
            const FString Stop = GetString(GetObject(Root, TEXT("delta")), TEXT("stop_reason"));
            if (!Stop.IsEmpty())
            {
                StopReason = Stop;
            }
            const int64 Output = GetInt(GetObject(Root, TEXT("usage")), TEXT("output_tokens"));
            if (Output > 0)
            {
                Usage.OutputTokens = Output;
            }
        }
        else if (Type == TEXT("error"))
        {
            StreamError = GetString(GetObject(Root, TEXT("error")), TEXT("message"));
        }
    }

    // Fallback for servers that ignore "stream": true and answer with a single JSON document.
    void ParseNonStreamed(const FString& Body)
    {
        const TSharedPtr<FJsonObject> Root = UEAssist::Json::Parse(Body);
        if (!Root.IsValid())
        {
            return;
        }
        const FString Text = Dialect == EUEAssistStreamDialect::Anthropic
            ? UEAssist::Json::GetPathString(Root, TEXT("content.0.text"))
            : UEAssist::Json::GetPathString(Root, TEXT("choices.0.message.content"));
        if (!Text.IsEmpty())
        {
            bSawEvent = true;
            AppendText(Text);
        }
    }
};

TSharedRef<FUEAssistHttpStream> FUEAssistHttpStream::Start(const FUEAssistStreamRequest& Request, FUEAssistChunkCallback InOnChunk, FDone InOnDone)
{
    TSharedRef<FUEAssistHttpStream> Stream = MakeShared<FUEAssistHttpStream>();
    Stream->OnChunk = MoveTemp(InOnChunk);
    Stream->OnDone = MoveTemp(InOnDone);
    Stream->Begin(Request);
    return Stream;
}

void FUEAssistHttpStream::Begin(const FUEAssistStreamRequest& Request)
{
    ProviderId = Request.ProviderId;
    Model = Request.Model;
    StartTime = FPlatformTime::Seconds();

    Shared = MakeShared<FShared, ESPMode::ThreadSafe>();
    Shared->Dialect = Request.Dialect;

    HttpRequest = FHttpModule::Get().CreateRequest();
    HttpRequest->SetURL(Request.Url);
    HttpRequest->SetVerb(TEXT("POST"));
    HttpRequest->SetHeader(TEXT("Content-Type"), TEXT("application/json"));
    HttpRequest->SetHeader(TEXT("Accept"), TEXT("text/event-stream"));
    for (const TPair<FString, FString>& Header : Request.Headers)
    {
        HttpRequest->SetHeader(Header.Key, Header.Value);
    }
    HttpRequest->SetContentAsString(Request.Body);
    HttpRequest->SetTimeout(Request.TimeoutSeconds);
    HttpRequest->SetActivityTimeout(Request.ActivityTimeoutSeconds);

    const TSharedPtr<FShared, ESPMode::ThreadSafe> SharedState = Shared;
    HttpRequest->SetResponseBodyReceiveStreamDelegateV2(FHttpRequestStreamDelegateV2::CreateLambda([SharedState](void* Ptr, int64& Length)
    {
        if (Length <= 0)
        {
            return;
        }
        FScopeLock Lock(&SharedState->Lock);
        const uint8* Bytes = static_cast<const uint8*>(Ptr);
        const int32 Num = static_cast<int32>(Length);
        const int32 Room = MaxRawBytes - SharedState->RawHead.Num();
        if (Room > 0)
        {
            SharedState->RawHead.Append(Bytes, FMath::Min(Room, Num));
        }
        SharedState->Parser.Feed(Bytes, Num, [&SharedState](const FString&, const FString& Data)
        {
            SharedState->HandleEvent(Data);
        });
    }));

    // The completion delegate keeps the stream alive until the request finishes; Complete() breaks the cycle.
    TSharedRef<FUEAssistHttpStream> Self = AsShared();
    HttpRequest->OnProcessRequestComplete().BindLambda([Self](FHttpRequestPtr, FHttpResponsePtr Response, bool bConnected)
    {
        Self->Complete(Response, bConnected);
    });

    TWeakPtr<FUEAssistHttpStream> WeakSelf = Self;
    Ticker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakSelf](float)
    {
        const TSharedPtr<FUEAssistHttpStream> Pinned = WeakSelf.Pin();
        if (!Pinned.IsValid() || Pinned->bFinished)
        {
            return false;
        }
        Pinned->FlushPending();
        return true;
    }), 0.05f);

    if (!HttpRequest->ProcessRequest())
    {
        HttpRequest->OnProcessRequestComplete().Unbind();
        FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Self](float)
        {
            Self->Complete(nullptr, false);
            return false;
        }));
    }
}

void FUEAssistHttpStream::FlushPending()
{
    FString Text;
    {
        FScopeLock Lock(&Shared->Lock);
        Text = MoveTemp(Shared->PendingText);
        Shared->PendingText.Reset();
    }
    if (!Text.IsEmpty() && OnChunk && !bCancelled)
    {
        OnChunk(Text);
    }
}

void FUEAssistHttpStream::Cancel()
{
    if (bFinished || bCancelled)
    {
        return;
    }
    bCancelled = true;
    if (HttpRequest.IsValid())
    {
        HttpRequest->CancelRequest();
    }
}

void FUEAssistHttpStream::Complete(FHttpResponsePtr Response, bool bConnected)
{
    if (bFinished)
    {
        return;
    }

    FString RawText;
    FUEAssistResponse Result;
    {
        FScopeLock Lock(&Shared->Lock);
        Shared->Parser.Flush([this](const FString&, const FString& Data)
        {
            Shared->HandleEvent(Data);
        });
        const FUTF8ToTCHAR Converted(reinterpret_cast<const ANSICHAR*>(Shared->RawHead.GetData()), Shared->RawHead.Num());
        RawText = FString(Converted.Length(), Converted.Get());
        if (!Shared->bSawEvent)
        {
            Shared->ParseNonStreamed(RawText);
        }
    }
    FlushPending();

    {
        FScopeLock Lock(&Shared->Lock);
        Result.Text = Shared->FullText.TrimStartAndEnd();
        Result.Usage = Shared->Usage;
        Result.TokensPerSecond = Shared->TokensPerSecond;
        Result.DraftTokens = Shared->DraftTokens;
        Result.DraftAcceptedTokens = Shared->DraftAcceptedTokens;
        Result.Model = Shared->ServedModel.IsEmpty() ? Model : Shared->ServedModel;
    }
    Result.ProviderId = ProviderId;
    Result.DurationSeconds = FPlatformTime::Seconds() - StartTime;

    const int32 Code = Response.IsValid() ? Response->GetResponseCode() : 0;
    const FString Host = HttpRequest.IsValid() ? HttpRequest->GetURL() : FString();
    if (bCancelled)
    {
        Result.bCancelled = true;
        Result.Error = TEXT("Annulé.");
    }
    else if (!bConnected || !Response.IsValid())
    {
        const bool bTimedOut = HttpRequest.IsValid() && HttpRequest->GetFailureReason() == EHttpFailureReason::TimedOut;
        Result.Error = bTimedOut
            ? FString::Printf(TEXT("Délai dépassé en attendant %s."), *Host)
            : FString::Printf(TEXT("Connexion impossible à %s."), *Host);
    }
    else if (Code < 200 || Code >= 300)
    {
        Result.Error = FString::Printf(TEXT("HTTP %d : %s"), Code, *UEAssist::Json::DescribeApiError(RawText));
    }
    else if (!Shared->StreamError.IsEmpty())
    {
        Result.Error = Shared->StreamError;
    }
    else if (Shared->StopReason == TEXT("refusal"))
    {
        Result.Error = TEXT("Le modèle a refusé la requête (stop_reason = refusal).");
    }
    else if (!Shared->bSawEvent)
    {
        Result.Error = FString::Printf(TEXT("Réponse inattendue : %s"), *UEAssist::Json::DescribeApiError(RawText));
    }
    else if (Result.Text.IsEmpty() && Shared->ReasoningChars > 0)
    {
        Result.Error = TEXT("Le modèle a utilisé tout son budget à réfléchir sans répondre. Désactive « Autoriser le raisonnement » (réglages > Local|Avancé) ou choisis un modèle sans raisonnement.");
    }
    else if (Result.Text.IsEmpty())
    {
        Result.Error = TEXT("Le modèle a renvoyé une réponse vide.");
    }
    else
    {
        Result.bSuccess = true;
        if (Shared->StopReason == TEXT("max_tokens") || Shared->StopReason == TEXT("length"))
        {
            Result.Warning = TEXT("Réponse tronquée : limite de tokens de sortie atteinte.");
        }
    }

    HttpRequest.Reset();
    FinishWith(MoveTemp(Result));
}

void FUEAssistHttpStream::FinishWith(FUEAssistResponse&& Response)
{
    bFinished = true;
    if (Ticker.IsValid())
    {
        FTSTicker::RemoveTicker(Ticker);
        Ticker.Reset();
    }
    FDone Done = MoveTemp(OnDone);
    OnDone = nullptr;
    OnChunk = nullptr;
    if (Done)
    {
        Done(MoveTemp(Response));
    }
}
