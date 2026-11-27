#include "AI/CapabilityRouter.h"

#include "AI/UEAssistBuild.h"
#include "AI/UEAssistPython.h"
#include "AI/ProviderRegistry.h"
#include "UEAssistSettings.h"
#include "Media/LocalImageGenerator.h"
#include "Media/OnlineMediaJobProvider.h"
#include "Runtime/UEAssistCapabilityStats.h"
#include "Runtime/UEAssistOnlineSession.h"

namespace
{
    bool HasAny(const TSet<FString>& Words, std::initializer_list<const TCHAR*> Terms)
    {
        for (const TCHAR* Term : Terms)
        {
            if (Words.Contains(Term))
            {
                return true;
            }
        }
        return false;
    }

    bool HasPrefix(const TArray<FString>& Words, std::initializer_list<const TCHAR*> Prefixes)
    {
        for (const FString& Word : Words)
        {
            for (const TCHAR* Prefix : Prefixes)
            {
                if (Word.StartsWith(Prefix))
                {
                    return true;
                }
            }
        }
        return false;
    }
}

TArray<FString> FCapabilityRouter::Tokenize(const FString& Prompt)
{
    TArray<FString> Words;
    FString Current;
    auto Flush = [&Words, &Current]()
    {
        while (Current.EndsWith(TEXT(".")))
        {
            Current.LeftChopInline(1);
        }
        if (!Current.IsEmpty())
        {
            Words.Add(Current.ToLower());
        }
        Current.Reset();
    };

    for (const TCHAR C : Prompt)
    {
        if (FChar::IsAlnum(C) || C == TEXT('+') || C == TEXT('_') || C == TEXT('.') || C > 127)
        {
            Current.AppendChar(C);
        }
        else
        {
            Flush();
        }
    }
    Flush();
    return Words;
}

EUEAssistTaskClass FCapabilityRouter::Classify(const FString& Prompt, bool bPlanOnly)
{
    if (bPlanOnly)
    {
        return EUEAssistTaskClass::Planning;
    }

    const TArray<FString> WordList = Tokenize(Prompt);
    const TSet<FString> Words(WordList);

    // Most specific first: an error message beats the words around it.
    if (HasAny(Words, { TEXT("erreur"), TEXT("erreurs"), TEXT("error"), TEXT("errors"), TEXT("crash"), TEXT("bug"), TEXT("warning"), TEXT("exception"), TEXT("assert"), TEXT("stacktrace"), TEXT("callstack") })
        || HasPrefix(WordList, { TEXT("compil"), TEXT("corrig"), TEXT("debug") }))
    {
        return EUEAssistTaskClass::Debug;
    }
    if (HasAny(Words, { TEXT("c++"), TEXT("cpp"), TEXT("python"), TEXT("blueprint"), TEXT("blueprints"), TEXT("code"), TEXT("build.cs"), TEXT("plugin"), TEXT("module"), TEXT("fonction"), TEXT("function"), TEXT("classe"), TEXT("class"), TEXT("script"), TEXT("uclass"), TEXT("uproperty"), TEXT("ufunction"), TEXT("header"), TEXT("implémente"), TEXT("implemente"), TEXT("implement") }))
    {
        return EUEAssistTaskClass::Code;
    }
    if (HasAny(Words, { TEXT("review"), TEXT("revue"), TEXT("relis"), TEXT("relire"), TEXT("audit"), TEXT("audite"), TEXT("valide"), TEXT("valider"), TEXT("vérifie"), TEXT("verifie") }))
    {
        return EUEAssistTaskClass::Review;
    }
    if (HasAny(Words, { TEXT("vidéo"), TEXT("video"), TEXT("cinématique"), TEXT("cinematique"), TEXT("clip") }))
    {
        return EUEAssistTaskClass::MediaVideo;
    }
    if (HasAny(Words, { TEXT("image"), TEXT("texture"), TEXT("illustration"), TEXT("sprite"), TEXT("concept"), TEXT("artwork") }))
    {
        return EUEAssistTaskClass::MediaImage;
    }
    if (HasAny(Words, { TEXT("architecture"), TEXT("plan"), TEXT("planifie"), TEXT("planifier"), TEXT("système"), TEXT("systeme"), TEXT("system"), TEXT("framework"), TEXT("conception"), TEXT("design"), TEXT("roadmap") }))
    {
        return EUEAssistTaskClass::Planning;
    }
    return EUEAssistTaskClass::General;
}

const TCHAR* FCapabilityRouter::MediaKindFor(EUEAssistWorkType WorkType)
{
    switch (WorkType)
    {
    case EUEAssistWorkType::Video: return UEAssist::MediaKind::Video;
    case EUEAssistWorkType::Model3D: return UEAssist::MediaKind::Model3D;
    default: return UEAssist::MediaKind::Image;
    }
}

EUEAssistEngine FCapabilityRouter::ResolveEngine(EUEAssistEngine Requested, EUEAssistWorkType WorkType, const FString& LocalProviderId, const FString& OnlineProviderId)
{
    if (Requested != EUEAssistEngine::Auto)
    {
        return Requested;
    }
    if (!FUEAssistOnlineSession::IsAllowedByProject() || OnlineProviderId.IsEmpty())
    {
        return EUEAssistEngine::Local;
    }
    const FUEAssistCapabilityStats& Stats = FUEAssistCapabilityStats::Get();
    return FUEAssistCapabilityStats::ChooseEngine(Stats.GetEntry(LocalProviderId, WorkType), Stats.GetEntry(OnlineProviderId, WorkType));
}

FString FCapabilityRouter::CapabilityId(const FUEAssistRouteDecision& Decision)
{
    switch (Decision.Kind)
    {
    case EUEAssistRouteKind::OnlineMedia: return Decision.MediaProviderId;
    case EUEAssistRouteKind::LocalImage: return TEXT("local-image");
    default: return Decision.Engine == EUEAssistEngine::Online ? Decision.ProviderId : TEXT("local");
    }
}

FUEAssistRouteDecision FCapabilityRouter::Resolve(const FUEAssistTaskSpec& Spec, const FProviderRegistry& Providers, const FOnlineMediaJobProvider* OnlineMedia, const FLocalImageGenerator* LocalImage) const
{
    FUEAssistRouteDecision Decision;
    Decision.TaskClass = Classify(Spec.Prompt, Spec.bPlanOnly);
    const UUEAssistSettings* Settings = GetDefault<UUEAssistSettings>();
    const UUEAssistProjectSettings* Rules = GetDefault<UUEAssistProjectSettings>();

    const bool bMedia = Spec.WorkType == EUEAssistWorkType::Image || Spec.WorkType == EUEAssistWorkType::Video || Spec.WorkType == EUEAssistWorkType::Model3D;
    FString OnlineMediaId;
    if (bMedia)
    {
        Decision.MediaKind = MediaKindFor(Spec.WorkType);
        OnlineMediaId = Spec.WorkType == EUEAssistWorkType::Video ? Settings->OnlineVideoProviderId
            : (Spec.WorkType == EUEAssistWorkType::Model3D ? Settings->Online3DProviderId : Settings->OnlineImageProviderId);
    }
    const FString OnlineLLMId = FProviderRegistry::GetOnlineLLMProviderId();
    // Images can be generated on this PC (stable-diffusion.cpp); Auto prefers it when it is set up.
    FString LocalImageWhy;
    const bool bLocalImageReady = LocalImage && LocalImage->IsConfigured(LocalImageWhy);
    if (Spec.WorkType == EUEAssistWorkType::Image && (Spec.Engine == EUEAssistEngine::Local || (Spec.Engine == EUEAssistEngine::Auto && bLocalImageReady)))
    {
        Decision.MediaKind = UEAssist::MediaKind::Image;
        Decision.Engine = EUEAssistEngine::Local;
        if (!bLocalImageReady)
        {
            Decision.Reason = LocalImageWhy.IsEmpty() ? TEXT("Génération d'images locale indisponible.") : LocalImageWhy;
            return Decision;
        }
        Decision.Kind = EUEAssistRouteKind::LocalImage;
        Decision.ProviderId = TEXT("local-image");
        Decision.Reason = TEXT("Image générée sur ce PC (stable-diffusion.cpp), puis importée en texture.");
        return Decision;
    }
    if (bMedia && Spec.Engine == EUEAssistEngine::Local)
    {
        Decision.Reason = TEXT("Les vidéos et modèles 3D sont générés par un fournisseur en ligne : choisis le moteur « En ligne » (Seedance, Meshy ou un fichier de fournisseur JSON).");
        return Decision;
    }
    // Media have no local generator: Auto means online for them.
    Decision.Engine = bMedia ? EUEAssistEngine::Online : ResolveEngine(Spec.Engine, Spec.WorkType, TEXT("local"), OnlineLLMId);
    if (Spec.Engine == EUEAssistEngine::Auto && !bMedia)
    {
        // Scores only choose between engines that can answer: no API key or no local model means the other one.
        FString OnlineWhy;
        FString LocalWhy;
        const bool bOnlineReady = FUEAssistOnlineSession::IsAllowedByProject() && Providers.IsReady(OnlineLLMId, OnlineWhy);
        const bool bLocalReady = Providers.IsReady(TEXT("local-director"), LocalWhy);
        if (Decision.Engine == EUEAssistEngine::Online && !bOnlineReady && bLocalReady)
        {
            Decision.Engine = EUEAssistEngine::Local;
        }
        else if (Decision.Engine == EUEAssistEngine::Local && !bLocalReady && bOnlineReady)
        {
            Decision.Engine = EUEAssistEngine::Online;
        }
    }
    const bool bOnline = Decision.Engine == EUEAssistEngine::Online;
    if (Spec.Engine == EUEAssistEngine::Auto && !bMedia)
    {
        Decision.Hint = FString::Printf(TEXT("Moteur Auto : %s d'après les taux de réussite mesurés."), bOnline ? TEXT("en ligne") : TEXT("local"));
    }

    if (bOnline && !FUEAssistOnlineSession::IsAllowedByProject())
    {
        Decision.Reason = TEXT("Les fournisseurs en ligne sont désactivés par les règles du projet (Paramètres du projet > Plugins > UE Assist - Règles du projet).");
        return Decision;
    }

    // Text-producing work types share the same provider choice.
    auto PickLLM = [&](const TCHAR* LocalRole, EUEAssistRouteKind Kind, const TCHAR* Reason)
    {
        FString Why;
        Decision.ProviderId = bOnline ? OnlineLLMId : FString(LocalRole);
        if (!Providers.IsReady(Decision.ProviderId, Why))
        {
            Decision.Reason = Why;
            return;
        }
        Decision.Kind = Kind;
        Decision.Reason = Reason;
    };

    FString Why;
    switch (Spec.WorkType)
    {
    case EUEAssistWorkType::Image:
    case EUEAssistWorkType::Video:
    case EUEAssistWorkType::Model3D:
    {
        const TCHAR* Label = Spec.WorkType == EUEAssistWorkType::Video ? TEXT("Vidéo") : (Spec.WorkType == EUEAssistWorkType::Model3D ? TEXT("Modèle 3D") : TEXT("Image"));
        Decision.MediaProviderId = OnlineMediaId;
        if (!OnlineMedia || !OnlineMedia->IsConfigured(Decision.MediaProviderId, Why))
        {
            Decision.Reason = Why.IsEmpty() ? TEXT("Fournisseur média en ligne indisponible.") : Why;
            return Decision;
        }
        const FUEAssistMediaProviderDef* Def = OnlineMedia->Find(Decision.MediaProviderId);
        if (Def && Def->Kind != Decision.MediaKind)
        {
            Decision.Reason = FString::Printf(TEXT("Le fournisseur %s produit du « %s », pas du « %s » (réglages > Média > En ligne)."), *Def->DisplayName, *Def->Kind, *Decision.MediaKind);
            return Decision;
        }
        Decision.Kind = EUEAssistRouteKind::OnlineMedia;
        Decision.Reason = FString::Printf(TEXT("%s en ligne via %s."), Label, *Decision.MediaProviderId);
        return Decision;
    }

    case EUEAssistWorkType::UnrealActions:
        PickLLM(TEXT("local-coder"), EUEAssistRouteKind::ActionPlan, TEXT("Plan d'actions Unreal (outils typés, aperçu puis application)."));
        return Decision;

    case EUEAssistWorkType::Agent:
        PickLLM(TEXT("local-coder"), EUEAssistRouteKind::Agent, TEXT("Agent : le modèle lit le niveau, les assets et les fichiers, puis agit avec les outils ; chaque écriture suit les règles du projet."));
        return Decision;

    case EUEAssistWorkType::PythonScript:
        if (!Rules->bAllowPythonScripts)
        {
            Decision.Reason = TEXT("Les scripts Python sont désactivés par les règles du projet.");
            return Decision;
        }
        if (!UEAssist::Python::IsAvailable())
        {
            Decision.Reason = TEXT("Le plugin « Python Editor Script Plugin » n'est pas activé dans ce projet (Édition > Plugins).");
            return Decision;
        }
        PickLLM(TEXT("local-coder"), EUEAssistRouteKind::PythonScript, TEXT("Script Python éditeur : aperçu, exécution dans une transaction annulable, correction automatique des erreurs."));
        return Decision;

    case EUEAssistWorkType::CppCode:
        if (!Rules->bAllowCodeChanges)
        {
            Decision.Reason = TEXT("Les modifications de code C++ sont désactivées par les règles du projet.");
            return Decision;
        }
        if (!UEAssist::Build::IsCodeProject())
        {
            Decision.Reason = TEXT("Ce projet n'a pas de code C++ (dossier Source). Ajoute une classe via Outils > Nouvelle classe C++ pour le convertir.");
            return Decision;
        }
        PickLLM(TEXT("local-coder"), EUEAssistRouteKind::CodeChange, TEXT("Code C++ : diff, sauvegarde, compilation et correction des erreurs."));
        return Decision;

    default:
        break;
    }

    if (Decision.TaskClass == EUEAssistTaskClass::MediaImage || Decision.TaskClass == EUEAssistTaskClass::MediaVideo)
    {
        Decision.Hint = TEXT("Cette demande ressemble à une génération média : choisis le type « Image », « Vidéo » ou « 3D » pour produire un fichier.");
    }

    if (bOnline)
    {
        // The online model keeps authority over the whole task: no local rewrite of its output.
        PickLLM(TEXT(""), EUEAssistRouteKind::SingleProvider, TEXT("Moteur en ligne."));
        return Decision;
    }

    switch (Spec.Route)
    {
    case EUEAssistRoute::Director:
        Decision.ProviderId = TEXT("local-director");
        Decision.Reason = TEXT("Rôle planificateur choisi par l'utilisateur.");
        break;
    case EUEAssistRoute::Coder:
        Decision.ProviderId = TEXT("local-coder");
        Decision.Reason = TEXT("Rôle codeur choisi par l'utilisateur.");
        break;
    case EUEAssistRoute::LocalTeam:
        Decision.ProviderId = TEXT("local-director");
        Decision.Reason = TEXT("Équipe locale : planificateur puis codeur, même modèle par défaut (pas de rechargement).");
        break;
    default:
    {
        const bool bCode = Decision.TaskClass == EUEAssistTaskClass::Code || Decision.TaskClass == EUEAssistTaskClass::Debug;
        Decision.ProviderId = bCode ? TEXT("local-coder") : TEXT("local-director");
        Decision.Reason = FString::Printf(TEXT("Tâche classée %s : rôle %s."), LexToString(Decision.TaskClass), bCode ? TEXT("codeur") : TEXT("planificateur"));
        break;
    }
    }

    if (!Providers.IsReady(Decision.ProviderId, Why) || (Spec.Route == EUEAssistRoute::LocalTeam && !Providers.IsReady(TEXT("local-coder"), Why)))
    {
        Decision.Reason = Why;
        return Decision;
    }
    Decision.Kind = Spec.Route == EUEAssistRoute::LocalTeam ? EUEAssistRouteKind::LocalTeam : EUEAssistRouteKind::SingleProvider;
    return Decision;
}

