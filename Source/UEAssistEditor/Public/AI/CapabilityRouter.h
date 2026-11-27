#pragma once

#include "CoreMinimal.h"
#include "UEAssistTypes.h"

class FProviderRegistry;
class FOnlineMediaJobProvider;

struct FUEAssistTaskSpec
{
    FString Prompt;
    EUEAssistEngine Engine = EUEAssistEngine::Local;
    EUEAssistWorkType WorkType = EUEAssistWorkType::TextCode;
    EUEAssistRoute Route = EUEAssistRoute::Auto;
    bool bPlanOnly = false;
    // Chat: tasks of the same conversation send the earlier exchanges back to the model (Texte / Code).
    FString ConversationId;
    // Files joined as references (documents, code, images, PDF).
    TArray<FString> Attachments;
};

enum class EUEAssistRouteKind : uint8
{
    None,
    SingleProvider,
    LocalTeam,
    ActionPlan,
    PythonScript,
    CodeChange,
    OnlineMedia,
    LocalImage,
    Agent
};

struct FUEAssistRouteDecision
{
    EUEAssistRouteKind Kind = EUEAssistRouteKind::None;
    EUEAssistTaskClass TaskClass = EUEAssistTaskClass::General;
    // Engine actually used (Auto resolved from capability scores).
    EUEAssistEngine Engine = EUEAssistEngine::Local;
    FString ProviderId;
    FString MediaProviderId;
    // Media only: "image", "video" or "3d".
    FString MediaKind;
    FString Reason;
    FString Hint;
};

/**
 * Routing table: the engine and work type chosen by the user always win;
 * keyword classification only picks the local role. An online authority is never passed through a local model.
 */
class UEASSISTEDITOR_API FCapabilityRouter
{
public:
    static EUEAssistTaskClass Classify(const FString& Prompt, bool bPlanOnly);
    static TArray<FString> Tokenize(const FString& Prompt);
    static const TCHAR* MediaKindFor(EUEAssistWorkType WorkType);
    // Auto engine: local unless measured scores show online is clearly better for this kind of work.
    static EUEAssistEngine ResolveEngine(EUEAssistEngine Requested, EUEAssistWorkType WorkType, const FString& LocalProviderId, const FString& OnlineProviderId);
    // Identifier under which capability scores are recorded ("local", online provider or media job id).
    static FString CapabilityId(const FUEAssistRouteDecision& Decision);

    // LocalImage (optional): stable-diffusion.cpp for images generated on this PC.
    FUEAssistRouteDecision Resolve(const FUEAssistTaskSpec& Spec, const FProviderRegistry& Providers, const FOnlineMediaJobProvider* OnlineMedia, const class FLocalImageGenerator* LocalImage = nullptr) const;
};
