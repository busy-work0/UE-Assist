#include "Extension/UEAssistExtension.h"

#include "Features/IModularFeatures.h"

namespace
{
    /** Built-in behaviour: every tool, no extra rule, step budget from the settings. */
    class FDefaultAgentPolicy final : public IUEAssistAgentPolicy
    {
    public:
        virtual int32 GetPriority() const override { return 0; }
        virtual FString GetName() const override { return TEXT("default"); }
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
