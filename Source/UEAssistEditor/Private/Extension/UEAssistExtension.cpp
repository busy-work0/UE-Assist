#include "Extension/UEAssistExtension.h"

#include "AI/UEAssistToolRanking.h"
#include "Features/IModularFeatures.h"

namespace
{
    /**
     * Built-in behaviour: every tool for online and strong local models, the tools relevant to the request for weak
     * local models (UEAssist::ToolRanking), no extra rule, step budget from the settings.
     */
    class FDefaultAgentPolicy final : public IUEAssistAgentPolicy
    {
    public:
        virtual int32 GetPriority() const override { return 0; }
        virtual FString GetName() const override { return TEXT("default"); }
        virtual TArray<FUEAssistAgentToolSpec> SelectTools(const FUEAssistAgentContext& Context, const TArray<FUEAssistAgentToolSpec>& All) const override
        {
            const TArray<FUEAssistAgentStep> NoSteps;
            const int32 Budget = UEAssist::ToolRanking::ToolBudget(All.Num(), Context.bOnline, Context.Profile);
            return UEAssist::ToolRanking::Select(All, Context.Goal, Context.Steps ? *Context.Steps : NoSteps, Budget);
        }
    };
}

namespace UEAssist::Extensions
{
    TArray<IUEAssistExtension*> GetAll()
    {
        return IModularFeatures::Get().GetModularFeatureImplementations<IUEAssistExtension>(IUEAssistExtension::GetModularFeatureName());
    }

    TSharedRef<IUEAssistAgentPolicy> GetAgentPolicy()
    {
        TSharedPtr<IUEAssistAgentPolicy> Best;
        for (const IUEAssistExtension* Extension : GetAll())
        {
            const TSharedPtr<IUEAssistAgentPolicy> Policy = Extension ? Extension->GetAgentPolicy() : nullptr;
            if (Policy.IsValid() && Policy->GetPriority() > 0 && (!Best.IsValid() || Policy->GetPriority() > Best->GetPriority()))
            {
                Best = Policy;
            }
        }
        return Best.IsValid() ? Best.ToSharedRef() : StaticCastSharedRef<IUEAssistAgentPolicy>(MakeShared<FDefaultAgentPolicy>());
    }

    FString FindPro()
    {
        for (const IUEAssistExtension* Extension : GetAll())
        {
            if (Extension && Extension->IsProModule())
            {
                return (Extension->GetExtensionName() + TEXT(" ") + Extension->GetExtensionVersion()).TrimEnd();
            }
        }
        return FString();
    }

    FString Describe()
    {
        TArray<FString> Parts;
        for (const IUEAssistExtension* Extension : GetAll())
        {
            if (Extension)
            {
                const FString Version = Extension->GetExtensionVersion();
                Parts.Add(Version.IsEmpty() ? Extension->GetExtensionName() : Extension->GetExtensionName() + TEXT(" ") + Version);
            }
        }
        return FString::Join(Parts, TEXT(", "));
    }
}
