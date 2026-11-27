#include "Media/OnlineMediaJobProvider.h"

#include "Core/UEAssistJson.h"
#include "GenericPlatform/GenericPlatformHttp.h"
#include "HAL/FileManager.h"
#include "HttpModule.h"
#include "Interfaces/IHttpResponse.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Runtime/UEAssistConfirm.h"
#include "Runtime/UEAssistHostTrust.h"
#include "Runtime/UEAssistCredentials.h"
#include "Runtime/UEAssistOnlineSession.h"
#include "Runtime/UEAssistProjectMemory.h"
#include "Runtime/UEAssistRunLogger.h"

#define LOCTEXT_NAMESPACE "UEAssistOnlineMedia"

namespace
{
    FString BytesToString(const TArray<uint8>& Bytes)
    {
        const FUTF8ToTCHAR Converted(reinterpret_cast<const ANSICHAR*>(Bytes.GetData()), Bytes.Num());
        return FString(Converted.Length(), Converted.Get());
    }

    FString StringField(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field, const TCHAR* Default = TEXT(""))
    {
        FString Value;
        if (Object.IsValid() && Object->TryGetStringField(Field, Value) && !Value.IsEmpty())
        {
            return Value;
        }
        return Default;
    }

    TSharedPtr<FJsonObject> ObjectField(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
    {
        const TSharedPtr<FJsonObject>* Found = nullptr;
        return (Object.IsValid() && Object->TryGetObjectField(Field, Found) && Found) ? *Found : nullptr;
    }

    bool ArrayContains(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field, const FString& Value)
    {
        const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
        if (!Object.IsValid() || !Object->TryGetArrayField(Field, Values) || !Values)
        {
            return false;
        }
        for (const TSharedPtr<FJsonValue>& Item : *Values)
        {
            FString Text;
            if (Item.IsValid() && Item->TryGetString(Text) && Text.Equals(Value, ESearchCase::IgnoreCase))
            {
                return true;
            }
        }
        return false;
    }
}

bool FOnlineMediaJobProvider::ParseDefinition(const FString& JsonText, FUEAssistMediaProviderDef& Out, FString& OutError)
{
    const TSharedPtr<FJsonObject> Root = UEAssist::Json::Parse(JsonText);
    if (!Root.IsValid())
    {
        OutError = TEXT("JSON invalide.");
        return false;
    }

    Out.Id = StringField(Root, TEXT("id"));
    Out.DisplayName = StringField(Root, TEXT("display_name"), *Out.Id);
    Out.Kind = StringField(Root, TEXT("kind"));
    Out.BaseUrl = StringField(Root, TEXT("base_url"));
    Out.ApiKeyName = StringField(Root, TEXT("api_key_env"));
    Out.AuthHeader = StringField(Root, TEXT("auth_header"), TEXT("Authorization"));
    // An explicit empty prefix is valid (raw key in x-api-key style headers).
    if (!Root->TryGetStringField(TEXT("auth_prefix"), Out.AuthPrefix))
    {
        Out.AuthPrefix = TEXT("Bearer ");
    }
    Out.Model = StringField(Root, TEXT("model"));
    Out.CostNote = StringField(Root, TEXT("cost_note"), TEXT("facturé par le fournisseur (voir sa grille tarifaire)"));
    Out.License = StringField(Root, TEXT("license"), TEXT("Voir les conditions du fournisseur."));
    Out.Submit = ObjectField(Root, TEXT("submit"));
    Out.Poll = ObjectField(Root, TEXT("poll"));
    Out.Result = ObjectField(Root, TEXT("result"));
    Out.CancelDef = ObjectField(Root, TEXT("cancel"));
    Out.Followup = ObjectField(Root, TEXT("followup"));
    const bool bVideo = Out.Kind == TEXT("video");
    const bool b3D = Out.Kind == TEXT("3d");
    Out.Format = StringField(Out.Result, TEXT("format"), bVideo ? TEXT("mp4") : (b3D ? TEXT("glb") : TEXT("png")));
    Out.ImportAs = StringField(Root, TEXT("import"), bVideo ? TEXT("media_source") : (b3D ? TEXT("static_mesh") : TEXT("texture")));
    while (Out.BaseUrl.EndsWith(TEXT("/")))
    {
        Out.BaseUrl.LeftChopInline(1);
    }

    const TArray<TSharedPtr<FJsonValue>>* DoneValues = nullptr;
    const bool bHasDoneValues = Out.Poll.IsValid() && Out.Poll->TryGetArrayField(TEXT("done_values"), DoneValues) && DoneValues && DoneValues->Num() > 0;
    if (Out.Id.IsEmpty() || (Out.Kind != TEXT("image") && !bVideo && !b3D) || Out.BaseUrl.IsEmpty()
        || !Out.Submit.IsValid() || StringField(Out.Submit, TEXT("path")).IsEmpty() || !ObjectField(Out.Submit, TEXT("body")).IsValid()
        || !Out.Poll.IsValid() || StringField(Out.Poll, TEXT("path")).IsEmpty() || StringField(Out.Poll, TEXT("status_field")).IsEmpty() || !bHasDoneValues
        || !Out.Result.IsValid() || StringField(Out.Result, TEXT("url_field")).IsEmpty()
        || (Out.Followup.IsValid() && (StringField(Out.Followup, TEXT("path")).IsEmpty() || !ObjectField(Out.Followup, TEXT("body")).IsValid())))
    {
        OutError = TEXT("Champs requis : id, kind (image|video|3d), base_url, submit.path, submit.body, poll.path, poll.status_field, poll.done_values, result.url_field (followup : path + body).");
        return false;
    }
    // id and format end up in file names; the provider file is shared by the team, so they are kept to plain names.
    if (Out.Id != FPaths::MakeValidFileName(Out.Id) || Out.Id.Contains(TEXT(".")) || Out.Format != FPaths::MakeValidFileName(Out.Format) || Out.Format.Contains(TEXT(".")))
    {
        OutError = TEXT("id et result.format doivent être des noms simples (lettres, chiffres, tirets), sans chemin ni point.");
        return false;
    }
    return true;
}

void FOnlineMediaJobProvider::AddDefinition(const FUEAssistMediaProviderDef& Definition)
{
    Definitions.RemoveAll([&Definition](const FUEAssistMediaProviderDef& Existing) { return Existing.Id == Definition.Id; });
    Definitions.Add(Definition);
}

void FOnlineMediaJobProvider::ReloadDefinitions()
{
    Definitions.Reset();
    for (const FString& Dir : { FUEAssistProjectMemory::GetPluginProvidersDir(), FUEAssistProjectMemory::GetProvidersDir() })
    {
        if (Dir.IsEmpty())
        {
            continue;
        }
        TArray<FString> Files;
        IFileManager::Get().FindFiles(Files, *FPaths::Combine(Dir, TEXT("*.json")), true, false);
        for (const FString& File : Files)
        {
            const FString Path = FPaths::Combine(Dir, File);
            FString Text;
            FUEAssistMediaProviderDef Def;
            FString Error;
            if (!FFileHelper::LoadFileToString(Text, *Path) || !ParseDefinition(Text, Def, Error))
            {
                FUEAssistRunLogger::Append(FString::Printf(TEXT("Fournisseur média ignoré (%s) : %s"), *Path, *Error));
                continue;
            }
            Def.SourceFile = Path;
            // Project files override the bundled templates with the same id.
            Definitions.RemoveAll([&Def](const FUEAssistMediaProviderDef& Existing) { return Existing.Id == Def.Id; });
            Definitions.Add(Def);
        }
    }
}

const FUEAssistMediaProviderDef* FOnlineMediaJobProvider::Find(const FString& Id) const
{
    return Definitions.FindByPredicate([&Id](const FUEAssistMediaProviderDef& Def) { return Def.Id == Id; });
}

bool FOnlineMediaJobProvider::IsConfigured(const FString& Id, FString& OutReason) const
{
    if (!FUEAssistOnlineSession::IsAllowedByProject())
    {
        OutReason = TEXT("Les fournisseurs en ligne sont désactivés par les règles du projet (Paramètres du projet > Plugins > UE Assist - Règles du projet).");
        return false;
    }
    if (Id.IsEmpty())
    {
        OutReason = TEXT("Aucun fournisseur média en ligne choisi (réglages > Média > En ligne).");
        return false;
    }
    const FUEAssistMediaProviderDef* Def = Find(Id);
    if (!Def)
    {
        OutReason = FString::Printf(TEXT("Fournisseur média en ligne introuvable : %s (Resources/Providers ou UE_ASSIST/providers)."), *Id);
        return false;
    }
    if (!Def->ApiKeyName.IsEmpty() && FUEAssistCredentials::Get(Def->ApiKeyName).IsEmpty())
    {
        OutReason = FString::Printf(TEXT("Clé API absente pour %s : définis %s ou utilise le bouton « Clés API »."), *Def->DisplayName, *Def->ApiKeyName);
        return false;
    }
    OutReason.Reset();
    return true;
}

FString FOnlineMediaJobProvider::MakeUrl(const FString& PathTemplate) const
{
    TMap<FString, FString> Values;
    // Server-supplied: encoded so it cannot change the request path.
    Values.Add(TEXT("task_id"), FGenericPlatformHttp::UrlEncode(TaskId));
    return JobDef.BaseUrl + UEAssist::Json::SubstituteText(PathTemplate, Values);
}

bool FOnlineMediaJobProvider::IsProviderUrl(const FString& Url) const
{
    // The base URL followed by a path or query, not merely the same characters (api.x.com.evil.net, api.x.com@host).
    if (!Url.StartsWith(JobDef.BaseUrl, ESearchCase::IgnoreCase))
    {
        return false;
    }
    if (Url.Len() == JobDef.BaseUrl.Len())
    {
        return true;
    }
    const TCHAR Next = Url[JobDef.BaseUrl.Len()];
    return Next == TEXT('/') || Next == TEXT('?');
}

void FOnlineMediaJobProvider::Send(const FString& Verb, const FString& Url, const FString& Body, float TimeoutSeconds, TFunction<void(bool, int32, const TArray<uint8>&)> OnResponse)
{
    const uint64 Generation = JobGeneration;
    const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
    JobRequest = Request;
    Request->SetURL(Url);
    Request->SetVerb(Verb);
    Request->SetTimeout(TimeoutSeconds);
    // The key is only sent to the provider's own API, never to download hosts (pre-signed URLs, CDNs).
    if (IsProviderUrl(Url) && !JobApiKey.IsEmpty())
    {
        Request->SetHeader(JobDef.AuthHeader, JobDef.AuthPrefix + JobApiKey);
    }
    if (!Body.IsEmpty())
    {
        Request->SetHeader(TEXT("Content-Type"), TEXT("application/json"));
        Request->SetContentAsString(Body);
    }

    TWeakPtr<FOnlineMediaJobProvider> WeakThis = AsShared();
    Request->OnProcessRequestComplete().BindLambda([WeakThis, Generation, OnResponse](FHttpRequestPtr, FHttpResponsePtr Response, bool bConnected)
    {
        const TSharedPtr<FOnlineMediaJobProvider> Self = WeakThis.Pin();
        if (!Self.IsValid() || Generation != Self->JobGeneration || !Self->bJobActive)
        {
            return;
        }
        Self->JobRequest.Reset();
        const bool bOk = bConnected && Response.IsValid();
        OnResponse(bOk, bOk ? Response->GetResponseCode() : 0, bOk ? Response->GetContent() : TArray<uint8>());
    });
    // A request refused before it starts (HTTP disabled, domain not allowed) completes synchronously, inside ProcessRequest:
    // the delegate above has then already run and cleared JobRequest, so nothing is reported twice.
    if (!Request->ProcessRequest() && JobRequest == Request)
    {
        Request->OnProcessRequestComplete().Unbind();
        JobRequest.Reset();
        OnResponse(false, 0, TArray<uint8>());
    }
}

void FOnlineMediaJobProvider::GenerateAsync(const FString& Id, const FString& Prompt, int32 Seed, FUEAssistStatusCallback OnStatus, FUEAssistMediaCallback OnDone)
{
    auto Fail = [&OnDone, &Id](const FString& Error, bool bCancelled)
    {
        FUEAssistMediaResult Result;
        Result.Source = Id;
        Result.Error = Error;
        Result.bCancelled = bCancelled;
        if (OnDone) { OnDone(Result); }
    };

    if (bJobActive)
    {
        Fail(TEXT("Un job média en ligne est déjà en cours."), false);
        return;
    }
    FString Reason;
    if (!IsConfigured(Id, Reason) || !FUEAssistOnlineSession::Get().CanStart(Reason))
    {
        Fail(Reason, false);
        return;
    }
    const FUEAssistMediaProviderDef Def = *Find(Id);

    const TCHAR* KindLabel = Def.Kind == TEXT("video") ? TEXT("vidéo") : (Def.Kind == TEXT("3d") ? TEXT("modèle 3D") : TEXT("image"));
    // The real host and key are shown: the display name comes from the provider file, which a project can supply.
    const bool bBundled = !FUEAssistProjectMemory::GetPluginProvidersDir().IsEmpty()
        && FPaths::IsUnderDirectory(FPaths::ConvertRelativePathToFull(Def.SourceFile), FPaths::ConvertRelativePathToFull(FUEAssistProjectMemory::GetPluginProvidersDir()));
    const FText Question = FText::Format(
        LOCTEXT("ConfirmOnlineJob", "Lancer un job {0} en ligne chez {1} ?\n\nServeur : {4}\nClé envoyée : {5}\nDéfini par : {6}\nCoût : {2}{3}\nLe prompt sera envoyé à ce serveur."),
        FText::FromString(KindLabel),
        FText::FromString(Def.DisplayName),
        FText::FromString(Def.CostNote),
        Def.Followup.IsValid() ? LOCTEXT("ConfirmFollowup", " (deux étapes : ébauche puis finition)") : FText::GetEmpty(),
        FText::FromString(UEAssist::HostTrust::HostOf(Def.BaseUrl)),
        FText::FromString(Def.ApiKeyName.IsEmpty() ? FString(TEXT("aucune")) : Def.ApiKeyName),
        FText::FromString(bBundled ? FString(TEXT("le plugin UE Assist")) : TEXT("ce projet (") + Def.SourceFile + TEXT(")")));
    if (!UEAssist::Confirm(LOCTEXT("ConfirmOnlineJobTitle", "Confirmer le job en ligne"), Question))
    {
        Fail(TEXT("Job en ligne annulé avant envoi."), true);
        return;
    }

    // A provider file supplied by the project must not receive a key on a host the user never approved.
    if (!bBundled && !Def.ApiKeyName.IsEmpty() && !UEAssist::HostTrust::ConfirmKeyDestination(Def.ApiKeyName, Def.BaseUrl, Reason))
    {
        Fail(Reason, true);
        return;
    }

    TMap<FString, FString> Texts;
    Texts.Add(TEXT("prompt"), Prompt);
    TMap<FString, double> Numbers;
    Numbers.Add(TEXT("seed"), static_cast<double>(Seed));
    const TSharedPtr<FJsonValue> BodyValue = UEAssist::Json::SubstitutePlaceholders(MakeShared<FJsonValueObject>(ObjectField(Def.Submit, TEXT("body"))), Texts, Numbers);

    bJobActive = true;
    ++JobGeneration;
    JobDef = Def;
    JobApiKey = Def.ApiKeyName.IsEmpty() ? FString() : FUEAssistCredentials::Get(Def.ApiKeyName);
    TaskId.Reset();
    JobPrompt = Prompt;
    JobSeed = Seed;
    bFollowupSubmitted = false;
    JobStart = FPlatformTime::Seconds();
    JobStatus = OnStatus;
    JobDone = OnDone;
    FUEAssistOnlineSession::Get().RecordRequest();

    if (JobStatus) { JobStatus(FString::Printf(TEXT("%s : envoi du job..."), *Def.DisplayName)); }
    SubmitStage(Def.Submit, UEAssist::Json::Serialize(BodyValue->AsObject().ToSharedRef()));
}

void FOnlineMediaJobProvider::SubmitStage(const TSharedPtr<FJsonObject>& StageDef, const FString& Body)
{
    TWeakPtr<FOnlineMediaJobProvider> WeakThis = AsShared();
    // The poll ticker must not fire while a stage is being submitted.
    if (PollTicker.IsValid())
    {
        FTSTicker::RemoveTicker(PollTicker);
        PollTicker.Reset();
    }
    const FString IdField = StringField(StageDef, TEXT("id_field"), *StringField(JobDef.Submit, TEXT("id_field"), TEXT("id")));
    Send(StringField(StageDef, TEXT("method"), TEXT("POST")), MakeUrl(StringField(StageDef, TEXT("path"))), Body, 60.0f,
        [WeakThis, IdField](bool bOk, int32 Code, const TArray<uint8>& Content)
    {
        const TSharedPtr<FOnlineMediaJobProvider> Self = WeakThis.Pin();
        if (!Self.IsValid())
        {
            return;
        }
        const FString Text = BytesToString(Content);
        const TSharedPtr<FJsonObject> Root = UEAssist::Json::Parse(Text);
        const FString Id = UEAssist::Json::GetPathString(Root, *IdField);
        if (!bOk || Code < 200 || Code >= 300 || Id.IsEmpty())
        {
            FUEAssistMediaResult Result;
            Result.Error = bOk
                ? FString::Printf(TEXT("%s a refusé le job (HTTP %d) : %s"), *Self->JobDef.DisplayName, Code, *UEAssist::Json::DescribeApiError(Text))
                : FString::Printf(TEXT("%s injoignable."), *Self->JobDef.DisplayName);
            Self->FinishJob(MoveTemp(Result));
            return;
        }
        Self->TaskId = Id;
        double IntervalSeconds = 5.0;
        Self->JobDef.Poll->TryGetNumberField(TEXT("interval_s"), IntervalSeconds);
        const float Interval = FMath::Max(1.0f, static_cast<float>(IntervalSeconds));
        Self->PollTicker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakThis](float DeltaTime)
        {
            const TSharedPtr<FOnlineMediaJobProvider> Inner = WeakThis.Pin();
            return Inner.IsValid() && Inner->PollTick(DeltaTime);
        }), Interval);
    });
}

bool FOnlineMediaJobProvider::PollTick(float)
{
    if (!bJobActive || TaskId.IsEmpty())
    {
        return false;
    }

    double TimeoutSeconds = 900.0;
    JobDef.Poll->TryGetNumberField(TEXT("timeout_s"), TimeoutSeconds);
    const double Elapsed = FPlatformTime::Seconds() - JobStart;
    if (Elapsed > TimeoutSeconds)
    {
        FUEAssistMediaResult Result;
        Result.Error = FString::Printf(TEXT("%s : délai dépassé (%.0f s)."), *JobDef.DisplayName, TimeoutSeconds);
        FinishJob(MoveTemp(Result));
        return false;
    }
    if (JobRequest.IsValid())
    {
        return true;
    }

    TWeakPtr<FOnlineMediaJobProvider> WeakThis = AsShared();
    const FString PollPath = bFollowupSubmitted ? StringField(JobDef.Followup, TEXT("poll_path"), *StringField(JobDef.Poll, TEXT("path"))) : StringField(JobDef.Poll, TEXT("path"));
    Send(StringField(JobDef.Poll, TEXT("method"), TEXT("GET")), MakeUrl(PollPath), FString(), 30.0f,
        [WeakThis, Elapsed](bool bOk, int32 Code, const TArray<uint8>& Content)
    {
        const TSharedPtr<FOnlineMediaJobProvider> Self = WeakThis.Pin();
        if (!Self.IsValid())
        {
            return;
        }
        if (bOk && Code >= 400 && Code < 500 && Code != 408 && Code != 429)
        {
            // Bad key, unknown job: waiting for the timeout would change nothing.
            FUEAssistMediaResult Result;
            Result.Error = FString::Printf(TEXT("%s : suivi du job refusé (HTTP %d) : %s"), *Self->JobDef.DisplayName, Code, *UEAssist::Json::DescribeApiError(BytesToString(Content)));
            Self->FinishJob(MoveTemp(Result));
            return;
        }
        if (!bOk || Code < 200 || Code >= 300)
        {
            // Transient: the next poll retries until the timeout.
            return;
        }
        const TSharedPtr<FJsonObject> Root = UEAssist::Json::Parse(BytesToString(Content));
        const FString State = UEAssist::Json::GetPathString(Root, *StringField(Self->JobDef.Poll, TEXT("status_field")));
        if (ArrayContains(Self->JobDef.Poll, TEXT("done_values"), State))
        {
            if (Self->PollTicker.IsValid())
            {
                FTSTicker::RemoveTicker(Self->PollTicker);
                Self->PollTicker.Reset();
            }
            if (Self->JobDef.Followup.IsValid() && !Self->bFollowupSubmitted)
            {
                // Second stage: the finished task id is injected as {{task_id}} (e.g. Meshy refine of a preview).
                TMap<FString, FString> Texts;
                Texts.Add(TEXT("prompt"), Self->JobPrompt);
                Texts.Add(TEXT("task_id"), Self->TaskId);
                TMap<FString, double> Numbers;
                Numbers.Add(TEXT("seed"), static_cast<double>(Self->JobSeed));
                const TSharedPtr<FJsonValue> Body = UEAssist::Json::SubstitutePlaceholders(MakeShared<FJsonValueObject>(ObjectField(Self->JobDef.Followup, TEXT("body"))), Texts, Numbers);
                Self->bFollowupSubmitted = true;
                if (Self->JobStatus) { Self->JobStatus(FString::Printf(TEXT("%s : étape 1 terminée, lancement de la finition..."), *Self->JobDef.DisplayName)); }
                Self->SubmitStage(Self->JobDef.Followup, UEAssist::Json::Serialize(Body->AsObject().ToSharedRef()));
                return;
            }
            const FString Url = UEAssist::Json::GetPathString(Root, *StringField(Self->JobDef.Result, TEXT("url_field")));
            if (Url.IsEmpty())
            {
                FUEAssistMediaResult Result;
                Result.Error = TEXT("Job terminé mais aucune URL de résultat trouvée (vérifie result.url_field).");
                Self->FinishJob(MoveTemp(Result));
                return;
            }
            Self->Download(Url);
        }
        else if (ArrayContains(Self->JobDef.Poll, TEXT("failed_values"), State))
        {
            const FString Detail = UEAssist::Json::GetPathString(Root, *StringField(Self->JobDef.Poll, TEXT("error_field"), TEXT("error.message")));
            FUEAssistMediaResult Result;
            Result.Error = FString::Printf(TEXT("%s : job en échec (%s)%s%s"), *Self->JobDef.DisplayName, *State, Detail.IsEmpty() ? TEXT("") : TEXT(" : "), *Detail);
            Self->FinishJob(MoveTemp(Result));
        }
        else if (Self->JobStatus)
        {
            Self->JobStatus(FString::Printf(TEXT("%s : %s (%.0f s)..."), *Self->JobDef.DisplayName, State.IsEmpty() ? TEXT("en attente") : *State, Elapsed));
        }
    });
    return true;
}

void FOnlineMediaJobProvider::Download(const FString& Url)
{
    if (JobStatus) { JobStatus(FString::Printf(TEXT("%s : téléchargement du résultat..."), *JobDef.DisplayName)); }
    TWeakPtr<FOnlineMediaJobProvider> WeakThis = AsShared();
    Send(TEXT("GET"), Url, FString(), 300.0f, [WeakThis](bool bOk, int32 Code, const TArray<uint8>& Content)
    {
        const TSharedPtr<FOnlineMediaJobProvider> Self = WeakThis.Pin();
        if (!Self.IsValid())
        {
            return;
        }
        const FString Destination = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("UE_ASSIST"), TEXT("media"), Self->JobDef.Id,
            FString::Printf(TEXT("%s_%s.%s"), *Self->JobDef.Id, *FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S")), *Self->JobDef.Format)));
        FUEAssistMediaResult Result;
        if (!bOk || Code != 200 || Content.IsEmpty() || !FFileHelper::SaveArrayToFile(Content, *Destination))
        {
            Result.Error = TEXT("Téléchargement du résultat impossible (les URL de résultat expirent vite : relance le job si besoin).");
        }
        else
        {
            Result.bSuccess = true;
            Result.Files.Add(Destination);
        }
        Self->FinishJob(MoveTemp(Result));
    });
}

void FOnlineMediaJobProvider::FinishJob(FUEAssistMediaResult&& Result)
{
    if (!bJobActive)
    {
        return;
    }
    bJobActive = false;
    ++JobGeneration;
    if (PollTicker.IsValid())
    {
        FTSTicker::RemoveTicker(PollTicker);
        PollTicker.Reset();
    }
    if (JobRequest.IsValid())
    {
        JobRequest->OnProcessRequestComplete().Unbind();
        JobRequest->CancelRequest();
        JobRequest.Reset();
    }
    JobApiKey.Reset();

    Result.Kind = JobDef.Kind;
    Result.Source = JobDef.Id;
    Result.Model = JobDef.Model;
    Result.License = JobDef.License;
    FUEAssistRunLogger::Append(FString::Printf(TEXT("Online media job %s/%s: success=%s error=%s"), *JobDef.Id, *TaskId, Result.bSuccess ? TEXT("true") : TEXT("false"), *Result.Error));

    FUEAssistMediaCallback Done = MoveTemp(JobDone);
    JobDone = nullptr;
    JobStatus = nullptr;
    if (Done)
    {
        Done(Result);
    }
}

void FOnlineMediaJobProvider::Cancel()
{
    if (!bJobActive)
    {
        return;
    }
    if (!TaskId.IsEmpty() && JobDef.CancelDef.IsValid())
    {
        const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
        Request->SetURL(MakeUrl(StringField(JobDef.CancelDef, TEXT("path"))));
        Request->SetVerb(StringField(JobDef.CancelDef, TEXT("method"), TEXT("DELETE")));
        Request->SetHeader(JobDef.AuthHeader, JobDef.AuthPrefix + JobApiKey);
        Request->SetTimeout(10.0f);
        Request->ProcessRequest();
    }
    else if (TaskId.IsEmpty())
    {
        // Cancelled while the submission is in flight: the provider may still create (and bill) the job.
        FUEAssistRunLogger::Append(FString::Printf(TEXT("Online media job %s annulé avant réception de son identifiant : vérifie chez le fournisseur qu'aucun job ne reste en cours."), *JobDef.Id));
    }
    FUEAssistMediaResult Result;
    Result.bCancelled = true;
    Result.Error = TEXT("Annulé.");
    FinishJob(MoveTemp(Result));
}

#undef LOCTEXT_NAMESPACE
