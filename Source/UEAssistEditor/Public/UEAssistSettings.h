#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "UEAssistSettings.generated.h"

UENUM()
enum class EUEAssistPerformanceProfile : uint8
{
    Fast UMETA(DisplayName="Rapide"),
    Balanced UMETA(DisplayName="Équilibré"),
    Quality UMETA(DisplayName="Qualité")
};

UENUM()
enum class EUEAssistOnlineLLM : uint8
{
    Anthropic UMETA(DisplayName="Anthropic (Claude)"),
    OpenAICompatible UMETA(DisplayName="Compatible OpenAI (OpenAI, OpenRouter, Mistral...)")
};

UENUM()
enum class EUEAssistRulePreset : uint8
{
    Prudent UMETA(DisplayName="Prudent"),
    Standard UMETA(DisplayName="Standard"),
    Libre UMETA(DisplayName="Libre"),
    Custom UMETA(DisplayName="Personnalisé")
};

UENUM()
enum class EUEAssistReviewMode : uint8
{
    None UMETA(DisplayName="Aucune"),
    Single UMETA(DisplayName="Un relecteur"),
    Double UMETA(DisplayName="Double revue (deux relecteurs)")
};

UENUM()
enum class EUEAssistSpeculativeMode : uint8
{
    // A small model of the same vocabulary drafts tokens when it helps and fits (UEAssist::Speculative::Plan).
    Auto UMETA(DisplayName="Auto"),
    Off UMETA(DisplayName="Désactivé")
};

/**
 * Per-user settings: machine paths, hardware tuning and online accounts, saved in Saved/Config (not shared).
 * Note: Unreal still reads a Config/DefaultEditorPerProjectUserSettings.ini shipped with a project as defaults, so a
 * project you do not trust can preset these values (as it can run any code): check them in the settings.
 */
UCLASS(Config=EditorPerProjectUserSettings, meta=(DisplayName="UE Assist"))
class UEASSISTEDITOR_API UUEAssistSettings : public UDeveloperSettings
{
    GENERATED_BODY()

public:
    UUEAssistSettings();

    virtual FName GetCategoryName() const override { return TEXT("Plugins"); }
    virtual FName GetSectionName() const override { return TEXT("UE Assist"); }

    // Empty: the llama.cpp shipped with the plugin (ThirdParty/llama.cpp).
    UPROPERTY(EditAnywhere, Config, Category="Local", meta=(FilePathFilter="exe", DisplayName="Exécutable llama-server (optionnel)", ToolTip="Vide : llama.cpp intégré au plugin (build CUDA pour une carte NVIDIA, Vulkan sinon, choisi automatiquement). Indique un autre llama-server.exe pour le remplacer ; s'il devient introuvable, le llama.cpp intégré reprend le relais."))
    FFilePath LlamaServerPath;

    UPROPERTY(EditAnywhere, Config, Category="Local", meta=(DisplayName="Dossier des modèles GGUF", ToolTip="Optionnel : dossier scanné pour la liste des modèles du panneau. Un modèle peut aussi être choisi n'importe où (bouton Parcourir... du panneau)."))
    FDirectoryPath ModelsRootPath;

    UPROPERTY(EditAnywhere, Config, Category="Local", meta=(FilePathFilter="gguf", DisplayName="Modèle principal (planificateur + codeur)", ToolTip="Fichier .gguf, n'importe où sur ce PC."))
    FFilePath MainModelPath;

    UPROPERTY(EditAnywhere, Config, Category="Local", meta=(FilePathFilter="gguf", DisplayName="Modèle codeur (optionnel)", ToolTip="Vide : le modèle principal joue les deux rôles, sans rechargement."))
    FFilePath CoderModelPath;

    // Models picked anywhere with "Parcourir...", listed in the panel (most recent first).
    UPROPERTY(Config)
    TArray<FString> RecentModelPaths;

    UPROPERTY(EditAnywhere, Config, Category="Local", meta=(DisplayName="Profil de performance"))
    EUEAssistPerformanceProfile PerformanceProfile = EUEAssistPerformanceProfile::Balanced;

    UPROPERTY(EditAnywhere, Config, Category="Local", meta=(ClampMin="0.0", ClampMax="8.0", DisplayName="Marge VRAM réservée à Unreal (Go)"))
    float UnrealVramMarginGB = 1.5f;

    UPROPERTY(EditAnywhere, Config, Category="Local", meta=(DisplayName="Prévenir avant de charger un modèle lent", ToolTip="Si le modèle ne tient pas en mémoire rapide (lecture depuis le disque, ou moins de 2 tokens/s estimés), le plugin affiche l'estimation de vitesse et demande s'il faut continuer. Il ne refuse jamais de lui-même : le modèle est réparti entre GPU, RAM et disque."))
    bool bConfirmSlowModelLoad = true;

    UPROPERTY(EditAnywhere, Config, Category="Local", meta=(DisplayName="Décharger le modèle pendant Play In Editor"))
    bool bUnloadModelDuringPIE = true;

    UPROPERTY(EditAnywhere, Config, Category="Local|Avancé", meta=(ClampMin="-1", ClampMax="999", DisplayName="Couches GPU", ToolTip="-1 = Auto (calculé), 0 = CPU seul, N = nombre de couches."))
    int32 GpuLayersOverride = -1;

    UPROPERTY(EditAnywhere, Config, Category="Local|Avancé", meta=(ClampMin="0", ClampMax="262144", DisplayName="Contexte (tokens)", ToolTip="0 = Auto selon le profil."))
    int32 ContextSizeOverride = 0;

    UPROPERTY(EditAnywhere, Config, Category="Local|Avancé", meta=(ClampMin="0", ClampMax="256", DisplayName="Threads CPU", ToolTip="0 = Auto (coeurs physiques - 2)."))
    int32 ThreadsOverride = 0;

    UPROPERTY(EditAnywhere, Config, Category="Local|Avancé", meta=(ClampMin="1024", ClampMax="65535", DisplayName="Port local", ToolTip="Le port suivant libre est utilisé si celui-ci est occupé."))
    int32 ServerPort = 8089;

    UPROPERTY(EditAnywhere, Config, Category="Local|Avancé", meta=(ClampMin="0.0", ClampMax="2.0", DisplayName="Température"))
    float Temperature = 0.2f;

    // Measured: 171 s for a 6 GB model with the editor open on a 16 GB RAM laptop.
    UPROPERTY(EditAnywhere, Config, Category="Local|Avancé", meta=(ClampMin="15", ClampMax="1200", DisplayName="Délai max de chargement du modèle (s)"))
    float ModelLoadTimeoutSeconds = 420.0f;

    UPROPERTY(EditAnywhere, Config, Category="Local|Avancé", meta=(ClampMin="30", ClampMax="7200", DisplayName="Délai max d'une requête locale (s)"))
    float LocalRequestTimeoutSeconds = 900.0f;

    UPROPERTY(EditAnywhere, Config, Category="Local|Avancé", meta=(DisplayName="Garder llama-server actif après fermeture de l'éditeur", ToolTip="Le prochain lancement de l'éditeur réutilise le modèle déjà chargé."))
    bool bKeepServerRunningAfterExit = false;

    UPROPERTY(EditAnywhere, Config, Category="Local|Avancé", meta=(DisplayName="Autoriser le raisonnement (thinking) du modèle local", ToolTip="Les modèles qui « réfléchissent » (Qwen3.x, DeepSeek-R1...) sont bien plus lents sur un petit GPU et peuvent épuiser leur budget avant de répondre. Désactivé : réponse directe."))
    bool bLocalModelThinking = false;

    UPROPERTY(EditAnywhere, Config, Category="Local|Avancé", meta=(DisplayName="Décodage spéculatif", ToolTip="Auto : si le dossier du modèle (ou la liste récente) contient un petit modèle du même vocabulaire, au plus 1/8 des paramètres, et qu'il tient en VRAM à côté du modèle entier, il propose des tokens que le modèle vérifie en un seul passage. Même texte, réponse plus rapide. Jamais avec la vision. Désactivé : jamais."))
    EUEAssistSpeculativeMode SpeculativeMode = EUEAssistSpeculativeMode::Auto;

    UPROPERTY(EditAnywhere, Config, Category="Local|Vision", meta=(DisplayName="Lire les images avec le modèle local", ToolTip="Charge le projecteur vision (fichier mmproj*.gguf) à côté du modèle quand il existe : le modèle peut alors lire les images jointes. Coûte un peu de VRAM."))
    bool bEnableVision = true;

    UPROPERTY(EditAnywhere, Config, Category="Local|Vision", meta=(FilePathFilter="gguf", DisplayName="Projecteur vision (mmproj, optionnel)", ToolTip="Vide : cherché automatiquement dans le dossier du modèle (mmproj*.gguf du même nom de modèle)."))
    FFilePath VisionProjectorPath;

    UPROPERTY(EditAnywhere, Config, Category="Chat", meta=(ClampMin="0", ClampMax="2000000", DisplayName="Taille max de l'historique envoyé (caractères)", ToolTip="0 = automatique : environ 40 % du contexte du modèle local, beaucoup plus en ligne. Les échanges les plus anciens sont retirés en premier."))
    int32 ChatHistoryMaxChars = 0;

    UPROPERTY(EditAnywhere, Config, Category="Agent", meta=(ClampMin="2", ClampMax="60", DisplayName="Étapes max par tâche", ToolTip="Nombre maximal d'appels d'outils de l'agent pour une demande ; la dernière étape est toujours la réponse finale."))
    int32 AgentMaxSteps = 15;

    UPROPERTY(EditAnywhere, Config, Category="Équipe", meta=(DisplayName="Escalade automatique en ligne", ToolTip="Quand le modèle local échoue après toutes ses corrections (plan, script, code), la même demande est relancée avec le moteur en ligne, si le projet l'autorise et qu'une clé est configurée."))
    bool bAutoEscalateOnline = false;

    UPROPERTY(EditAnywhere, Config, Category="Équipe", meta=(DisplayName="Revue avant application", ToolTip="Un ou deux relecteurs critiquent le plan, le script ou le code avant que tu l'appliques. Ils n'écrivent jamais dans Unreal."))
    EUEAssistReviewMode ReviewMode = EUEAssistReviewMode::None;

    UPROPERTY(EditAnywhere, Config, Category="Équipe", meta=(DisplayName="Correction des erreurs de compilation par le modèle local", ToolTip="Stratégie « En ligne + debug local » : le modèle en ligne garde l'architecture, le modèle local corrige seulement les erreurs de compilation, dans un périmètre borné."))
    bool bLocalDebugForOnline = false;

    UPROPERTY(EditAnywhere, Config, Category="Équipe", meta=(DisplayName="Moteur Auto par scores mesurés", ToolTip="Ajoute le moteur « Auto » : local ou en ligne selon les taux de réussite mesurés sur tes tâches (Saved/UE_ASSIST/capabilities.json)."))
    bool bCapabilityRouting = false;

    UPROPERTY(EditAnywhere, Config, Category="Code", meta=(DisplayName="Cible de compilation", ToolTip="Vide : <Projet>Editor (détectée dans Source/*.Target.cs)."))
    FString CppTargetName;

    UPROPERTY(EditAnywhere, Config, Category="Code", meta=(DisplayName="Utiliser Live Coding si possible", ToolTip="Recompile les .cpp sans fermer l'éditeur. Sinon (ou pour les en-têtes), l'éditeur se ferme, compile et se rouvre en reprenant la tâche."))
    bool bUseLiveCoding = true;

    UPROPERTY(Config)
    bool bFirstRunWizardDone = false;

    UPROPERTY(EditAnywhere, Config, Category="En ligne", meta=(DisplayName="Fournisseur LLM en ligne"))
    EUEAssistOnlineLLM OnlineLLM = EUEAssistOnlineLLM::Anthropic;

    UPROPERTY(EditAnywhere, Config, Category="En ligne", meta=(ClampMin="1", ClampMax="1000", DisplayName="Requêtes en ligne max par session"))
    int32 MaxOnlineRequestsPerSession = 30;

    UPROPERTY(EditAnywhere, Config, Category="En ligne", meta=(ClampMin="30", ClampMax="3600", DisplayName="Délai max d'une requête en ligne (s)"))
    float OnlineRequestTimeoutSeconds = 600.0f;

    UPROPERTY(EditAnywhere, Config, Category="En ligne|Anthropic", meta=(DisplayName="Modèle"))
    FString AnthropicModel;

    UPROPERTY(EditAnywhere, Config, Category="En ligne|Anthropic", meta=(DisplayName="URL de base", ToolTip="https://api.anthropic.com (modifiable pour un proxy d'entreprise ou un serveur de test)."))
    FString AnthropicBaseUrl;

    UPROPERTY(EditAnywhere, Config, Category="En ligne|Anthropic", meta=(DisplayName="Nom de la clé API", ToolTip="Variable d'environnement ou entrée du coffre Windows (bouton Clés API du panneau)."))
    FString AnthropicApiKeyName;

    UPROPERTY(EditAnywhere, Config, Category="En ligne|Anthropic", meta=(ClampMin="1024", ClampMax="128000", DisplayName="Tokens de sortie max"))
    int32 AnthropicMaxTokens = 32000;

    UPROPERTY(EditAnywhere, Config, Category="En ligne|Anthropic", meta=(DisplayName="Repli automatique en cas de refus", ToolTip="Paramètre fallbacks=\"default\" : si le modèle refuse, l'API relance la requête sur le modèle de repli recommandé."))
    bool bAnthropicServerSideFallback = true;

    UPROPERTY(EditAnywhere, Config, Category="En ligne|Anthropic", meta=(ClampMin="0.0", DisplayName="Prix entrée ($ / million de tokens)"))
    float AnthropicInputPricePerMTok = 4.0f;

    UPROPERTY(EditAnywhere, Config, Category="En ligne|Anthropic", meta=(ClampMin="0.0", DisplayName="Prix sortie ($ / million de tokens)"))
    float AnthropicOutputPricePerMTok = 20.0f;

    UPROPERTY(EditAnywhere, Config, Category="En ligne|Compatible OpenAI", meta=(DisplayName="URL de base", ToolTip="Ex. https://api.openai.com/v1, https://openrouter.ai/api/v1, https://api.mistral.ai/v1"))
    FString OpenAIBaseUrl;

    UPROPERTY(EditAnywhere, Config, Category="En ligne|Compatible OpenAI", meta=(DisplayName="Modèle", ToolTip="Identifiant exact du modèle chez le fournisseur."))
    FString OpenAIModel;

    UPROPERTY(EditAnywhere, Config, Category="En ligne|Compatible OpenAI", meta=(DisplayName="Nom de la clé API"))
    FString OpenAIApiKeyName;

    UPROPERTY(EditAnywhere, Config, Category="En ligne|Compatible OpenAI", meta=(ClampMin="256", ClampMax="128000", DisplayName="Tokens de sortie max"))
    int32 OpenAIMaxTokens = 16000;

    UPROPERTY(EditAnywhere, Config, Category="En ligne|Compatible OpenAI", meta=(ClampMin="0.0", DisplayName="Prix entrée ($ / million de tokens)", ToolTip="0 = coût non calculé."))
    float OpenAIInputPricePerMTok = 0.0f;

    UPROPERTY(EditAnywhere, Config, Category="En ligne|Compatible OpenAI", meta=(ClampMin="0.0", DisplayName="Prix sortie ($ / million de tokens)"))
    float OpenAIOutputPricePerMTok = 0.0f;


    UPROPERTY(EditAnywhere, Config, Category="Média|En ligne", meta=(DisplayName="Fournisseur image en ligne", ToolTip="Identifiant d'un fichier de fournisseur (Resources/Providers ou UE_ASSIST/providers)."))
    FString OnlineImageProviderId;

    UPROPERTY(EditAnywhere, Config, Category="Média|En ligne", meta=(DisplayName="Fournisseur vidéo en ligne"))
    FString OnlineVideoProviderId;

    UPROPERTY(EditAnywhere, Config, Category="Média|En ligne", meta=(DisplayName="Fournisseur 3D en ligne"))
    FString Online3DProviderId;


    UPROPERTY(EditAnywhere, Config, Category="Média|Image locale", meta=(FilePathFilter="exe", DisplayName="Exécutable sd-cli (optionnel)", ToolTip="Vide : stable-diffusion.cpp du plugin (ThirdParty/stable-diffusion.cpp, installé par Tools/Get-StableDiffusionCpp.ps1)."))
    FFilePath LocalImageExePath;

    UPROPERTY(EditAnywhere, Config, Category="Média|Image locale", meta=(FilePathFilter="Modèles image (*.safetensors;*.gguf;*.ckpt)|*.safetensors;*.gguf;*.ckpt", DisplayName="Modèle image (fichier complet)", ToolTip="Stable Diffusion 1.x/2.x, SDXL, SD-Turbo... en un seul fichier (.safetensors, .gguf, .ckpt). Pour Flux, SD3, Qwen-Image ou Z-Image, utilise plutôt les champs de la section Avancé."))
    FFilePath ImageModelPath;

    UPROPERTY(EditAnywhere, Config, Category="Média|Image locale", meta=(ClampMin="64", ClampMax="2048", DisplayName="Largeur (px)", ToolTip="512 pour SD 1.x, 1024 pour SDXL et Flux. Multiple de 64."))
    int32 ImageWidth = 512;

    UPROPERTY(EditAnywhere, Config, Category="Média|Image locale", meta=(ClampMin="64", ClampMax="2048", DisplayName="Hauteur (px)"))
    int32 ImageHeight = 512;

    UPROPERTY(EditAnywhere, Config, Category="Média|Image locale", meta=(ClampMin="1", ClampMax="150", DisplayName="Étapes", ToolTip="20 à 30 pour SD/SDXL ; 1 à 4 pour les modèles Turbo/Lightning/Schnell."))
    int32 ImageSteps = 20;

    UPROPERTY(EditAnywhere, Config, Category="Média|Image locale", meta=(ClampMin="0.0", ClampMax="30.0", DisplayName="CFG scale", ToolTip="7 pour SD/SDXL ; 1 pour les modèles Turbo et Flux."))
    float ImageCfgScale = 7.0f;

    UPROPERTY(EditAnywhere, Config, Category="Média|Image locale", meta=(DisplayName="Prompt négatif", ToolTip="Ce qu'il faut éviter (ex. : flou, texte, filigrane). Ignoré par les modèles sans CFG."))
    FString ImageNegativePrompt;

    UPROPERTY(EditAnywhere, Config, Category="Média|Image locale", meta=(DisplayName="Libérer la VRAM du modèle de texte", ToolTip="Décharge le modèle local de texte avant de générer une image (il se recharge à la demande suivante). Conseillé sous 12 Go de VRAM."))
    bool bFreeVramForImages = true;

    UPROPERTY(EditAnywhere, Config, Category="Média|Image locale", meta=(DisplayName="Poids en RAM (petite VRAM)", ToolTip="Option --offload-to-cpu : les poids restent en RAM et passent sur le GPU au besoin. Plus lent, mais tient sur 4 Go de VRAM."))
    bool bImageOffloadToCpu = false;

    UPROPERTY(EditAnywhere, Config, Category="Média|Image locale|Avancé", meta=(FilePathFilter="Modèles (*.safetensors;*.gguf)|*.safetensors;*.gguf", DisplayName="Modèle de diffusion séparé", ToolTip="Flux, SD3.5, Qwen-Image, Z-Image : le modèle de diffusion seul (--diffusion-model), avec le VAE et les encodeurs de texte ci-dessous."))
    FFilePath ImageDiffusionModelPath;

    UPROPERTY(EditAnywhere, Config, Category="Média|Image locale|Avancé", meta=(FilePathFilter="Modèles (*.safetensors;*.gguf)|*.safetensors;*.gguf", DisplayName="VAE"))
    FFilePath ImageVaePath;

    UPROPERTY(EditAnywhere, Config, Category="Média|Image locale|Avancé", meta=(FilePathFilter="Modèles (*.safetensors;*.gguf)|*.safetensors;*.gguf", DisplayName="Encodeur CLIP-L"))
    FFilePath ImageClipLPath;

    UPROPERTY(EditAnywhere, Config, Category="Média|Image locale|Avancé", meta=(FilePathFilter="Modèles (*.safetensors;*.gguf)|*.safetensors;*.gguf", DisplayName="Encodeur T5-XXL"))
    FFilePath ImageT5Path;

    UPROPERTY(EditAnywhere, Config, Category="Média|Image locale|Avancé", meta=(FilePathFilter="Modèles (*.safetensors;*.gguf)|*.safetensors;*.gguf", DisplayName="Encodeur LLM (Qwen-Image, Flux 2, Z-Image)", ToolTip="Option --llm de stable-diffusion.cpp."))
    FFilePath ImageLlmPath;

    UPROPERTY(EditAnywhere, Config, Category="Média|Image locale|Avancé", meta=(DisplayName="Méthode d'échantillonnage", ToolTip="Vide = défaut du modèle. Ex. : euler, euler_a, dpm++2m, lcm."))
    FString ImageSamplingMethod;

    UPROPERTY(EditAnywhere, Config, Category="Média|Image locale|Avancé", meta=(ClampMin="30", ClampMax="7200", DisplayName="Délai max d'une image (s)"))
    float ImageTimeoutSeconds = 1800.0f;

    UPROPERTY(EditAnywhere, Config, Category="Média|Import 3D", meta=(DisplayName="Collision simple (boîte)"))
    bool bImport3DCollision = true;

    UPROPERTY(EditAnywhere, Config, Category="Média|Import 3D", meta=(DisplayName="Activer Nanite"))
    bool bImport3DNanite = false;

    UPROPERTY(EditAnywhere, Config, Category="Média|Import 3D", meta=(ClampMin="0", ClampMax="100000", DisplayName="Taille cible (cm)", ToolTip="0 : garder l'échelle du fichier. Sinon, la plus grande dimension est mise à cette taille."))
    float Import3DTargetSizeCm = 0.0f;

    FString ResolveModelPath(const FString& Path) const;
    FString GetMainModel() const { return ResolveModelPath(MainModelPath.FilePath); }
    FString GetCoderModel() const;
    // Adds a model picked anywhere to RecentModelPaths (10 at most). The caller saves the config.
    void RememberModel(const FString& Path);
};

/**
 * Project rules shared by the team (versioned in Config/DefaultEditor.ini).
 * Hard rules are enforced by code; soft rules are sent to the model with every request.
 */
UCLASS(Config=Editor, DefaultConfig, meta=(DisplayName="UE Assist - Règles du projet"))
class UEASSISTEDITOR_API UUEAssistProjectSettings : public UDeveloperSettings
{
    GENERATED_BODY()

public:
    UUEAssistProjectSettings();

    virtual FName GetCategoryName() const override { return TEXT("Plugins"); }
    virtual FName GetSectionName() const override { return TEXT("UE Assist Rules"); }

#if WITH_EDITOR
    virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;
#endif

    UPROPERTY(EditAnywhere, Config, Category="Jeu de règles", meta=(DisplayName="Jeu de règles", ToolTip="Prudent : lecture et création confirmées, pas de suppression ni de code. Standard : tout est proposé puis confirmé. Libre : moins de confirmations, corrections automatiques. Modifier une règle à la main passe en Personnalisé."))
    EUEAssistRulePreset RulePreset = EUEAssistRulePreset::Standard;

    UPROPERTY(EditAnywhere, Config, Category="Règles dures", meta=(DisplayName="Racines autorisées", ToolTip="Chemins de package où l'IA peut écrire. Le niveau courant doit s'y trouver ; les médias générés sont importés dans la première racine."))
    TArray<FString> AllowedContentRoots;

    UPROPERTY(EditAnywhere, Config, Category="Règles dures", meta=(DisplayName="Dossiers de code autorisés", ToolTip="Dossiers (relatifs au projet) où l'IA peut écrire du C++. .Build.cs, .Target.cs et .uproject restent interdits."))
    TArray<FString> AllowedSourceDirs;

    UPROPERTY(EditAnywhere, Config, Category="Règles dures", meta=(DisplayName="Confirmer avant toute écriture", ToolTip="Création, modification, sauvegarde et import. Les suppressions, scripts et fichiers de code demandent toujours de cliquer APPLIQUER pour la première proposition ; désactivé (Libre), les corrections automatiques d'une tâche déjà approuvée s'appliquent sans redemander, sauf si le script corrigé contient un motif risqué."))
    bool bConfirmBeforeWrite = true;

    UPROPERTY(EditAnywhere, Config, Category="Règles dures", meta=(DisplayName="Autoriser les suppressions", ToolTip="Toujours confirmées."))
    bool bAllowDeletion = true;

    UPROPERTY(EditAnywhere, Config, Category="Règles dures", meta=(DisplayName="Autoriser les scripts Python", ToolTip="Niveau « projet critique » : le script est affiché et doit être appliqué à la main."))
    bool bAllowPythonScripts = true;

    UPROPERTY(EditAnywhere, Config, Category="Règles dures", meta=(DisplayName="Autoriser les modifications de code C++", ToolTip="Niveau « projet critique » : diff affiché, copie de sauvegarde, application à la main."))
    bool bAllowCodeChanges = true;

    UPROPERTY(EditAnywhere, Config, Category="Règles dures", meta=(DisplayName="Confirmer avant compilation"))
    bool bConfirmCompile = true;

    UPROPERTY(EditAnywhere, Config, Category="Règles dures", meta=(ClampMin="1", ClampMax="5000", DisplayName="Acteurs max par tâche"))
    int32 MaxActorsPerTask = 200;

    UPROPERTY(EditAnywhere, Config, Category="Règles dures", meta=(ClampMin="1", ClampMax="5", DisplayName="Exécutions max par tâche", ToolTip="Première exécution comprise : 3 = une exécution puis au plus 2 corrections automatiques. Au-delà, la tâche passe en « décision utilisateur requise » au lieu de boucler."))
    int32 MaxCorrectionAttempts = 3;

    UPROPERTY(EditAnywhere, Config, Category="Règles dures", meta=(DisplayName="Autoriser les fournisseurs en ligne", ToolTip="Désactivé : aucune requête ne quitte la machine (LLM, image, vidéo, 3D)."))
    bool bAllowOnlineProviders = false;

    UPROPERTY(EditAnywhere, Config, Category="Règles souples", meta=(DisplayName="Règles transmises à l'IA"))
    TArray<FString> SoftRules;

    FString GetPrimaryRoot() const;
    void ApplyPreset(EUEAssistRulePreset Preset);
};
