#pragma once

#include "CoreMinimal.h"
#include "AI/UEAssistAgent.h"
#include "Core/UEAssistModelProfile.h"
#include "Features/IModularFeature.h"

/**
 * Extension API of UE Assist. Another plugin (an add-on, or a separate commercial module) extends UE Assist without
 * changing it: it implements IUEAssistExtension and registers it as a modular feature, usually in StartupModule:
 *
 *     IModularFeatures::Get().RegisterModularFeature(IUEAssistExtension::GetModularFeatureName(), &MyExtension);
 *
 * and unregisters it in ShutdownModule. UE Assist discovers the registered extensions when a task starts.
 *
 * What an extension can do:
 *  - add agent tools (read or write). Write tools always go through UE Assist's safety: project rules, confirmation,
 *    one undoable transaction. An extension cannot replace a built-in tool or bypass the rules;
 *  - provide an agent policy (tool selection, extra instructions, step budget). The policy with the highest priority
 *    is used; without any extension, the built-in default policy runs: every tool for online and strong local models,
 *    the tools relevant to the request for weak local models (UEAssist::ToolRanking in AI/UEAssistToolRanking.h, which
 *    an extension policy can call as well).
 */

/** Information the agent policy receives for each step. */
struct FUEAssistAgentContext
{
    FString Goal;
    // Online model, or local model (path) for profile-based policies.
    bool bOnline = false;
    FString ProviderId;
    FString ModelPath;
    // Local model: facts from the file, calibration results and what earlier real tasks taught (size, vision,
    // reliability, speed), read when the task started. Empty path online.
    FUEAssistModelProfile Profile;
    const TArray<FUEAssistAgentStep>* Steps = nullptr;
};

/** How the agent works: which tools it sees, extra rules, how many steps it may take. */
class UEASSISTEDITOR_API IUEAssistAgentPolicy
{
public:
    virtual ~IUEAssistAgentPolicy() = default;

    // Higher wins when several extensions provide a policy. The built-in policy has priority 0.
    virtual int32 GetPriority() const = 0;
    virtual FString GetName() const = 0;
    // Tools shown to the model for this step (a subset of All; final_answer is always added).
    virtual TArray<FUEAssistAgentToolSpec> SelectTools(const FUEAssistAgentContext& Context, const TArray<FUEAssistAgentToolSpec>& All) const { return All; }
    // Appended to the agent instructions (domain rules, conventions of a studio...).
    virtual FString GetExtraInstructions(const FUEAssistAgentContext& Context) const { return FString(); }
    // Maximum number of steps; Default comes from the settings.
    virtual int32 GetMaxSteps(const FUEAssistAgentContext& Context, int32 Default) const { return Default; }
};

/** A tool brought by an extension. Execute runs on the game thread; bOutError marks a failed or refused call. */
struct FUEAssistExtensionTool
{
    FUEAssistAgentToolSpec Spec;
    // Write tools: called once UE Assist has confirmed the call and opened its undo transaction. Execute must not ask
    // for a confirmation itself (UEAssist::Confirm): during an agent step the question goes to the panel and the call
    // runs again after the answer, repeating whatever it did before asking.
    TFunction<FString(const TSharedPtr<FJsonObject>& Args, bool& bOutError)> Execute;
    // Optional, write tools: reads the state back after a successful Execute (game thread, read-only, after the undo
    // transaction) and returns Verified or Mismatch with its line, built with UEAssist::Verify. Without it the write
    // counts as not verifiable and the observation is left exactly as Execute returned it.
    TFunction<FUEAssistVerification(const TSharedPtr<FJsonObject>& Args)> Verify;
};

class UEASSISTEDITOR_API IUEAssistExtension : public IModularFeature
{
public:
    static FName GetModularFeatureName()
    {
        static const FName Name(TEXT("UEAssistExtension"));
        return Name;
    }

    virtual ~IUEAssistExtension() = default;

    virtual FString GetExtensionName() const = 0;
    virtual FString GetExtensionVersion() const { return FString(); }
    // Agent tools added by this extension.
    virtual TArray<FUEAssistExtensionTool> GetAgentTools() const { return {}; }
    // Agent policy of this extension, or null.
    virtual TSharedPtr<IUEAssistAgentPolicy> GetAgentPolicy() const { return nullptr; }
    // The official UE Assist Pro module answers true: the panel then shows "Pro" as active.
    virtual bool IsProModule() const { return false; }
};

namespace UEAssist::Extensions
{
    UEASSISTEDITOR_API TArray<IUEAssistExtension*> GetAll();
    // The registered policy with the highest priority, or the built-in default policy.
    UEASSISTEDITOR_API TSharedRef<IUEAssistAgentPolicy> GetAgentPolicy();
    // "Name 1.2, Other 0.3": shown in the panel and the logs.
    UEASSISTEDITOR_API FString Describe();
    // "UE Assist Pro 1.0" when a Pro module is loaded, empty otherwise.
    UEASSISTEDITOR_API FString FindPro();
}
