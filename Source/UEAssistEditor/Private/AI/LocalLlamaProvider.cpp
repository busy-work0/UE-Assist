#include "AI/LocalLlamaProvider.h"

#include "AI/UEAssistHttpStream.h"
#include "AI/LocalLlamaServer.h"
#include "Core/UEAssistAttachments.h"
#include "Core/UEAssistJson.h"
#include "Core/UEAssistTuning.h"
#include "UEAssistSettings.h"
#include "Misc/Paths.h"
#include "Runtime/UEAssistResourceGovernor.h"

FLocalLlamaProvider::FLocalLlamaProvider(ERole InRole, TSharedRef<FLocalLlamaServer> InServer, TSharedRef<FUEAssistResourceGovernor> InGovernor)
    : Role(InRole)
    , Server(InServer)
    , Governor(InGovernor)
{
}

FString FLocalLlamaProvider::GetProviderId() const
{
    return Role == ERole::Director ? TEXT("local-director") : TEXT("local-coder");
}

FString FLocalLlamaProvider::GetDisplayName() const
{
    return Role == ERole::Director ? TEXT("Local (planificateur)") : TEXT("Local (codeur)");
}

FString FLocalLlamaProvider::ResolveModelPath() const
{
    const UUEAssistSettings* Settings = GetDefault<UUEAssistSettings>();
    return Role == ERole::Director ? Settings->GetMainModel() : Settings->GetCoderModel();
}

bool FLocalLlamaProvider::IsConfigured(FString& OutReason) const
{
    OutReason = FLocalLlamaServer::ValidateSetup(ResolveModelPath());
    return OutReason.IsEmpty();
}

void FLocalLlamaProvider::ExecuteAsync(const FUEAssistRequest& Request, FUEAssistChunkCallback OnChunk, FUEAssistCompletionCallback OnComplete)
{
    auto Fail = [this, &OnComplete](const FString& Error)
    {
        FUEAssistResponse Response;
        Response.ProviderId = GetProviderId();
        Response.Error = Error;
        if (OnComplete) { OnComplete(Response); }
    };

    if (ActiveCallId != 0)
    {
        Fail(TEXT("Le modèle local traite déjà une requête."));
        return;
    }

    FString Reason;
    if (!IsConfigured(Reason))
    {
        Fail(Reason);
        return;
    }
    if (Request.HasAttachmentOfKind(EUEAssistAttachmentKind::Pdf))
    {
        Fail(TEXT("Le modèle local ne lit pas les PDF : exporte le document en .txt ou .md, ou utilise le moteur en ligne (Anthropic lit les PDF)."));
        return;
    }

    const UUEAssistSettings* Settings = GetDefault<UUEAssistSettings>();
    if (Governor->IsPlayInEditorActive() && Settings->bUnloadModelDuringPIE)
    {
        Fail(TEXT("Play In Editor en cours : le modèle local est en pause jusqu'à la fin de la session."));
        return;
    }
    if (!Governor->TryAcquire(EUEAssistGpuClient::LocalLLM, Reason))
    {
        Fail(Reason);
        return;
    }

    const uint64 CallId = ++NextCallId;
    ActiveCallId = CallId;
    CallStart = FPlatformTime::Seconds();
    PendingComplete = OnComplete;

    const FString ModelPath = ResolveModelPath();
    TWeakPtr<FLocalLlamaProvider> WeakThis = AsShared();
    Server->EnsureReady(ModelPath, [WeakThis, CallId, Request, OnChunk, OnComplete](bool bReady, const FString& Error)
    {
        const TSharedPtr<FLocalLlamaProvider> Self = WeakThis.Pin();
        if (!Self.IsValid() || Self->ActiveCallId != CallId)
        {
            return;
        }
        if (!bReady)
        {
            FUEAssistResponse Response;
            Response.Error = Error;
            Self->Finish(CallId, MoveTemp(Response), OnComplete);
            return;
        }
        if (Request.HasAttachmentOfKind(EUEAssistAttachmentKind::Image) && !Self->Server->GetStatus().bVision)
        {
            FUEAssistResponse Response;
            Response.Error = TEXT("Ce modèle local ne lit pas les images : il faut un modèle vision (Qwen-VL, Gemma 3, Mistral Small 3.x...) avec son fichier mmproj*.gguf dans le même dossier, ou le réglage Local > Vision > Projecteur. Sinon, retire l'image ou utilise le moteur en ligne.");
            Self->Finish(CallId, MoveTemp(Response), OnComplete);
            return;
        }
        Self->StartChat(CallId, Request, OnChunk, OnComplete);
    });
}

void FLocalLlamaProvider::StartChat(uint64 CallId, const FUEAssistRequest& Request, FUEAssistChunkCallback OnChunk, FUEAssistCompletionCallback OnComplete)
{
    const UUEAssistSettings* Settings = GetDefault<UUEAssistSettings>();

    // System prompt, earlier turns of the conversation, then the message with its attachments (images as data URI).
    const TArray<TSharedPtr<FJsonValue>> Messages = UEAssist::Attachments::BuildOpenAIMessages(Request, false);

    // Reasoning models spend their whole budget thinking on a small GPU: answer directly unless the user allows it.
    const bool bThinking = Settings->bLocalModelThinking;
    const int32 MaxTokens = Request.MaxOutputTokens + (bThinking ? 4096 : 0);

    TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
    Body->SetStringField(TEXT("model"), TEXT("local"));
    Body->SetArrayField(TEXT("messages"), Messages);
    Body->SetBoolField(TEXT("stream"), true);
    Body->SetNumberField(TEXT("max_tokens"), MaxTokens);
    if (!bThinking)
    {
        TSharedRef<FJsonObject> TemplateArgs = MakeShared<FJsonObject>();
        TemplateArgs->SetBoolField(TEXT("enable_thinking"), false);
        Body->SetObjectField(TEXT("chat_template_kwargs"), TemplateArgs);
    }
    Body->SetNumberField(TEXT("temperature"), Request.Temperature);
    // Stable system prompt first: llama-server reuses the cached prefix between requests.
    Body->SetBoolField(TEXT("cache_prompt"), true);
    if (Request.ResponseSchema.IsValid())
    {
        // Grammar-constrained output. Both schema placements are sent for compatibility across llama-server versions.
        TSharedRef<FJsonObject> Wrapper = MakeShared<FJsonObject>();
        Wrapper->SetStringField(TEXT("name"), TEXT("ue_assist_response"));
        Wrapper->SetObjectField(TEXT("schema"), Request.ResponseSchema);
        TSharedRef<FJsonObject> Format = MakeShared<FJsonObject>();
        Format->SetStringField(TEXT("type"), TEXT("json_schema"));
        Format->SetObjectField(TEXT("json_schema"), Wrapper);
        Format->SetObjectField(TEXT("schema"), Request.ResponseSchema);
        Body->SetObjectField(TEXT("response_format"), Format);
    }

    FUEAssistStreamRequest StreamRequest;
    StreamRequest.Url = Server->GetBaseUrl() + TEXT("/v1/chat/completions");
    if (!Server->GetStatus().ApiKey.IsEmpty())
    {
        StreamRequest.Headers.Add(TEXT("Authorization"), TEXT("Bearer ") + Server->GetStatus().ApiKey);
    }
    StreamRequest.Body = UEAssist::Json::Serialize(Body);
    StreamRequest.Dialect = EUEAssistStreamDialect::OpenAI;
    StreamRequest.ProviderId = GetProviderId();
    StreamRequest.Model = FPaths::GetBaseFilename(ResolveModelPath());
    StreamRequest.TimeoutSeconds = UEAssist::Tuning::RequestTimeout(MaxTokens, Server->GetStatus().LastTokensPerSecond, Settings->LocalRequestTimeoutSeconds);
    StreamRequest.ActivityTimeoutSeconds = FMath::Min(300.0f, StreamRequest.TimeoutSeconds);

    TWeakPtr<FLocalLlamaProvider> WeakThis = AsShared();
    ActiveStream = FUEAssistHttpStream::Start(StreamRequest, OnChunk, [WeakThis, CallId, OnComplete](FUEAssistResponse&& Response)
    {
        if (const TSharedPtr<FLocalLlamaProvider> Self = WeakThis.Pin())
        {
            Self->Finish(CallId, MoveTemp(Response), OnComplete);
        }
    });
}

void FLocalLlamaProvider::Finish(uint64 CallId, FUEAssistResponse&& Response, const FUEAssistCompletionCallback& OnComplete)
{
    if (CallId != ActiveCallId)
    {
        return;
    }
    ActiveCallId = 0;
    ActiveStream.Reset();
    PendingComplete = nullptr;
    Governor->Release(EUEAssistGpuClient::LocalLLM);

    if (Response.ProviderId.IsEmpty())
    {
        Response.ProviderId = GetProviderId();
    }
    if (Response.Model.IsEmpty())
    {
        Response.Model = FPaths::GetBaseFilename(ResolveModelPath());
    }
    if (Response.Error.Contains(TEXT("Failed to load image"), ESearchCase::IgnoreCase))
    {
        Response.Error += TEXT(" : llama.cpp n'a pas pu décoder l'image jointe (fichier abîmé ou format inhabituel). Réenregistre-la en PNG ou JPG standard.");
    }
    if (Response.DurationSeconds <= 0.0)
    {
        Response.DurationSeconds = FPlatformTime::Seconds() - CallStart;
    }
    Server->ReportTokensPerSecond(Response.TokensPerSecond);
    Server->ReportDraftAcceptance(Response.DraftTokens, Response.DraftAcceptedTokens);
    if (OnComplete)
    {
        OnComplete(Response);
    }
}

void FLocalLlamaProvider::Cancel()
{
    if (ActiveCallId == 0)
    {
        return;
    }
    if (const TSharedPtr<FUEAssistHttpStream> Stream = ActiveStream)
    {
        Stream->Cancel();
        return;
    }

    // Still waiting for the model: stop waiting now; the server keeps loading for the next request.
    const FUEAssistCompletionCallback Callback = PendingComplete;
    FUEAssistResponse Response;
    Response.bCancelled = true;
    Response.Error = TEXT("Annulé.");
    Finish(ActiveCallId, MoveTemp(Response), Callback);
}
