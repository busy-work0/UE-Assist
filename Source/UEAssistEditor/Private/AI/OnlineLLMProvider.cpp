#include "AI/OnlineLLMProvider.h"

#include "AI/UEAssistHttpStream.h"
#include "Core/UEAssistAttachments.h"
#include "Core/UEAssistJson.h"
#include "UEAssistSettings.h"
#include "Runtime/UEAssistCredentials.h"
#include "Runtime/UEAssistHostTrust.h"
#include "Runtime/UEAssistOnlineSession.h"

FString FOnlineLLMProvider::GetProviderId() const
{
    return Kind == EKind::Anthropic ? TEXT("online-anthropic") : TEXT("online-openai");
}

FString FOnlineLLMProvider::GetDisplayName() const
{
    return Kind == EKind::Anthropic ? TEXT("Claude (Anthropic)") : TEXT("Compatible OpenAI");
}

bool FOnlineLLMProvider::UsesServerSideFallback(const FString& Model)
{
    return Model.StartsWith(TEXT("claude-opus-5")) || Model.StartsWith(TEXT("claude-fable-5")) || Model.StartsWith(TEXT("claude-sonnet-5-5"));
}

bool FOnlineLLMProvider::IsConfigured(FString& OutReason) const
{
    if (!FUEAssistOnlineSession::IsAllowedByProject())
    {
        OutReason = TEXT("Les fournisseurs en ligne sont désactivés par les règles du projet (Paramètres du projet > Plugins > UE Assist - Règles du projet).");
        return false;
    }

    const UUEAssistSettings* Settings = GetDefault<UUEAssistSettings>();
    const FString KeyName = Kind == EKind::Anthropic ? Settings->AnthropicApiKeyName : Settings->OpenAIApiKeyName;
    const FString Model = Kind == EKind::Anthropic ? Settings->AnthropicModel : Settings->OpenAIModel;
    if (Kind == EKind::OpenAICompatible && Settings->OpenAIBaseUrl.TrimStartAndEnd().IsEmpty())
    {
        OutReason = TEXT("URL de base du fournisseur compatible OpenAI manquante.");
        return false;
    }
    if (Model.TrimStartAndEnd().IsEmpty())
    {
        OutReason = FString::Printf(TEXT("Identifiant de modèle manquant pour %s (réglages > En ligne)."), *GetDisplayName());
        return false;
    }
    if (FUEAssistCredentials::Get(KeyName).IsEmpty())
    {
        OutReason = FString::Printf(TEXT("Clé API absente : définis la variable d'environnement %s ou utilise le bouton « Clés API » du panneau."), *KeyName);
        return false;
    }
    OutReason.Reset();
    return true;
}

bool FOnlineLLMProvider::BuildStreamRequest(const FUEAssistRequest& Request, FUEAssistStreamRequest& Out, FString& OutError) const
{
    const UUEAssistSettings* Settings = GetDefault<UUEAssistSettings>();
    Out.ProviderId = GetProviderId();
    Out.TimeoutSeconds = Settings->OnlineRequestTimeoutSeconds;
    Out.ActivityTimeoutSeconds = FMath::Min(300.0f, Settings->OnlineRequestTimeoutSeconds);

    TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
    Body->SetBoolField(TEXT("stream"), true);

    if (Kind == EKind::Anthropic)
    {
        const FString Model = Settings->AnthropicModel.TrimStartAndEnd();
        Out.Model = Model;
        Out.Dialect = EUEAssistStreamDialect::Anthropic;
        // Configurable for a corporate proxy or a local test server; the key only goes to this per-user URL.
        FString BaseUrl = Settings->AnthropicBaseUrl.TrimStartAndEnd();
        if (BaseUrl.IsEmpty())
        {
            BaseUrl = TEXT("https://api.anthropic.com");
        }
        while (BaseUrl.EndsWith(TEXT("/")))
        {
            BaseUrl.LeftChopInline(1);
        }
        BaseUrl.RemoveFromEnd(TEXT("/v1"));
        Out.Url = BaseUrl + TEXT("/v1/messages");
        Out.Headers.Add(TEXT("x-api-key"), FUEAssistCredentials::Get(Settings->AnthropicApiKeyName));
        Out.Headers.Add(TEXT("anthropic-version"), TEXT("2023-06-01"));

        Body->SetStringField(TEXT("model"), Model);
        Body->SetNumberField(TEXT("max_tokens"), Settings->AnthropicMaxTokens);
        if (!Request.SystemInstruction.IsEmpty())
        {
            // The system prompt is the stable prefix (instructions, project rules, tool catalog): mark it cacheable.
            TSharedRef<FJsonObject> CacheControl = MakeShared<FJsonObject>();
            CacheControl->SetStringField(TEXT("type"), TEXT("ephemeral"));
            TSharedRef<FJsonObject> SystemBlock = MakeShared<FJsonObject>();
            SystemBlock->SetStringField(TEXT("type"), TEXT("text"));
            SystemBlock->SetStringField(TEXT("text"), Request.SystemInstruction);
            SystemBlock->SetObjectField(TEXT("cache_control"), CacheControl);
            Body->SetArrayField(TEXT("system"), { MakeShared<FJsonValueObject>(SystemBlock) });
        }
        // Earlier turns, then the message; images and PDF become image and document blocks.
        Body->SetArrayField(TEXT("messages"), UEAssist::Attachments::BuildAnthropicMessages(Request));
        if (Request.ResponseSchema.IsValid())
        {
            TSharedRef<FJsonObject> Format = MakeShared<FJsonObject>();
            Format->SetStringField(TEXT("type"), TEXT("json_schema"));
            Format->SetObjectField(TEXT("schema"), Request.ResponseSchema);
            TSharedRef<FJsonObject> OutputConfig = MakeShared<FJsonObject>();
            OutputConfig->SetObjectField(TEXT("format"), Format);
            Body->SetObjectField(TEXT("output_config"), OutputConfig);
        }
        if (Settings->bAnthropicServerSideFallback && UsesServerSideFallback(Model))
        {
            // On a policy refusal the API re-runs the request on the recommended fallback model.
            Body->SetStringField(TEXT("fallbacks"), TEXT("default"));
            Out.Headers.Add(TEXT("anthropic-beta"), TEXT("server-side-fallback-2026-07-01"));
        }
    }
    else
    {
        FString BaseUrl = Settings->OpenAIBaseUrl.TrimStartAndEnd();
        while (BaseUrl.EndsWith(TEXT("/")))
        {
            BaseUrl.LeftChopInline(1);
        }
        const FString Model = Settings->OpenAIModel.TrimStartAndEnd();
        // The host itself, not a substring: "https://other.example/api.openai.com" is not OpenAI.
        const bool bOfficialOpenAI = UEAssist::HostTrust::HostOf(BaseUrl) == TEXT("api.openai.com");
        Out.Model = Model;
        Out.Dialect = EUEAssistStreamDialect::OpenAI;
        Out.Url = BaseUrl + TEXT("/chat/completions");
        Out.Headers.Add(TEXT("Authorization"), TEXT("Bearer ") + FUEAssistCredentials::Get(Settings->OpenAIApiKeyName));

        if (!bOfficialOpenAI && Request.HasAttachmentOfKind(EUEAssistAttachmentKind::Pdf))
        {
            OutError = TEXT("Ce fournisseur compatible OpenAI ne reçoit pas les PDF : exporte le document en .txt ou .md (Anthropic et l'API officielle d'OpenAI lisent les PDF).");
            return false;
        }
        const TArray<TSharedPtr<FJsonValue>> Messages = UEAssist::Attachments::BuildOpenAIMessages(Request, bOfficialOpenAI);
        Body->SetStringField(TEXT("model"), Model);
        Body->SetArrayField(TEXT("messages"), Messages);
        if (bOfficialOpenAI)
        {
            // Current OpenAI models take max_completion_tokens and reject custom temperatures.
            Body->SetNumberField(TEXT("max_completion_tokens"), Settings->OpenAIMaxTokens);
            TSharedRef<FJsonObject> StreamOptions = MakeShared<FJsonObject>();
            StreamOptions->SetBoolField(TEXT("include_usage"), true);
            Body->SetObjectField(TEXT("stream_options"), StreamOptions);
        }
        else
        {
            Body->SetNumberField(TEXT("max_tokens"), Settings->OpenAIMaxTokens);
            Body->SetNumberField(TEXT("temperature"), Request.Temperature);
        }
        if (Request.ResponseSchema.IsValid())
        {
            TSharedRef<FJsonObject> Wrapper = MakeShared<FJsonObject>();
            Wrapper->SetStringField(TEXT("name"), TEXT("ue_assist_response"));
            Wrapper->SetObjectField(TEXT("schema"), Request.ResponseSchema);
            Wrapper->SetBoolField(TEXT("strict"), false);
            TSharedRef<FJsonObject> Format = MakeShared<FJsonObject>();
            Format->SetStringField(TEXT("type"), TEXT("json_schema"));
            Format->SetObjectField(TEXT("json_schema"), Wrapper);
            Body->SetObjectField(TEXT("response_format"), Format);
        }
    }

    Out.Body = UEAssist::Json::Serialize(Body);
    return true;
}

void FOnlineLLMProvider::ApplyCost(FUEAssistUsage& Usage) const
{
    const UUEAssistSettings* Settings = GetDefault<UUEAssistSettings>();
    const double InputPrice = Kind == EKind::Anthropic ? Settings->AnthropicInputPricePerMTok : Settings->OpenAIInputPricePerMTok;
    const double OutputPrice = Kind == EKind::Anthropic ? Settings->AnthropicOutputPricePerMTok : Settings->OpenAIOutputPricePerMTok;
    if (InputPrice <= 0.0 && OutputPrice <= 0.0)
    {
        return;
    }
    double Cost = static_cast<double>(Usage.InputTokens) * InputPrice + static_cast<double>(Usage.OutputTokens) * OutputPrice;
    if (Kind == EKind::Anthropic)
    {
        // Anthropic reports cache writes (x1.25) and cache reads (x0.1) separately from input_tokens.
        Cost += static_cast<double>(Usage.CacheWriteTokens) * InputPrice * 1.25 + static_cast<double>(Usage.CacheReadTokens) * InputPrice * 0.1;
    }
    Usage.CostUsd = Cost / 1000000.0;
}

void FOnlineLLMProvider::ExecuteAsync(const FUEAssistRequest& Request, FUEAssistChunkCallback OnChunk, FUEAssistCompletionCallback OnComplete)
{
    auto Fail = [this, &OnComplete](const FString& Error)
    {
        FUEAssistResponse Response;
        Response.ProviderId = GetProviderId();
        Response.Error = Error;
        if (OnComplete) { OnComplete(Response); }
    };

    if (bBusy)
    {
        Fail(TEXT("Une requête en ligne est déjà en cours."));
        return;
    }
    FString Reason;
    if (!IsConfigured(Reason) || !FUEAssistOnlineSession::Get().CanStart(Reason))
    {
        Fail(Reason);
        return;
    }

    FUEAssistStreamRequest StreamRequest;
    if (!BuildStreamRequest(Request, StreamRequest, Reason))
    {
        Fail(Reason);
        return;
    }
    // The base URL can come from settings preset by a project: the key only goes to a host the user trusts.
    const UUEAssistSettings* KeySettings = GetDefault<UUEAssistSettings>();
    if (!UEAssist::HostTrust::ConfirmKeyDestination(Kind == EKind::Anthropic ? KeySettings->AnthropicApiKeyName : KeySettings->OpenAIApiKeyName, StreamRequest.Url, Reason))
    {
        Fail(Reason);
        return;
    }

    FUEAssistOnlineSession::Get().RecordRequest();
    bBusy = true;
    TWeakPtr<FOnlineLLMProvider> WeakThis = AsShared();
    ActiveStream = FUEAssistHttpStream::Start(StreamRequest, OnChunk, [WeakThis, OnComplete](FUEAssistResponse&& Response)
    {
        const TSharedPtr<FOnlineLLMProvider> Self = WeakThis.Pin();
        if (!Self.IsValid())
        {
            return;
        }
        Self->bBusy = false;
        Self->ActiveStream.Reset();
        Self->ApplyCost(Response.Usage);
        FUEAssistOnlineSession::Get().RecordUsage(Response.Usage);
        if (OnComplete)
        {
            OnComplete(Response);
        }
    });
}

void FOnlineLLMProvider::Cancel()
{
    if (const TSharedPtr<FUEAssistHttpStream> Stream = ActiveStream)
    {
        Stream->Cancel();
    }
}
