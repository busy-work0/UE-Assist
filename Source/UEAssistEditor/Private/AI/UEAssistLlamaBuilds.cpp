#include "AI/UEAssistLlamaBuilds.h"

#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"

namespace UEAssist::LlamaBuilds
{
    FString GetBundledRoot()
    {
        static const FString Root = []()
        {
            const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("UEAssist"));
            return Plugin.IsValid() ? FPaths::ConvertRelativePathToFull(FPaths::Combine(Plugin->GetBaseDir(), TEXT("ThirdParty"), TEXT("llama.cpp"))) : FString();
        }();
        return Root;
    }

    const TCHAR* Label(EUEAssistLlamaBuild Build)
    {
        switch (Build)
        {
        case EUEAssistLlamaBuild::Cuda: return TEXT("CUDA");
        case EUEAssistLlamaBuild::Vulkan: return TEXT("Vulkan");
        default: return TEXT("personnalisé");
        }
    }

    TArray<FUEAssistLlamaCandidate> GetCandidates(const FString& CustomExe)
    {
        return GetCandidates(CustomExe, GetBundledRoot());
    }

    TArray<FUEAssistLlamaCandidate> GetCandidates(const FString& CustomExe, const FString& BundledRoot)
    {
        TArray<FUEAssistLlamaCandidate> Candidates;
        const FString Custom = CustomExe.TrimStartAndEnd();
        if (!Custom.IsEmpty())
        {
            const FString Full = FPaths::ConvertRelativePathToFull(Custom);
            if (FPaths::FileExists(Full))
            {
                Candidates.Add({ EUEAssistLlamaBuild::Custom, Full });
                return Candidates;
            }
        }
#if PLATFORM_WINDOWS
        if (!BundledRoot.IsEmpty())
        {
            struct FBundledBuild
            {
                EUEAssistLlamaBuild Build;
                const TCHAR* Folder;
            };
            const FBundledBuild Bundled[] = {
                { EUEAssistLlamaBuild::Cuda, TEXT("win64-cuda") },
                { EUEAssistLlamaBuild::Vulkan, TEXT("win64-vulkan") }
            };
            for (const FBundledBuild& Entry : Bundled)
            {
                const FString Exe = FPaths::Combine(BundledRoot, Entry.Folder, TEXT("llama-server.exe"));
                if (FPaths::FileExists(Exe))
                {
                    Candidates.Add({ Entry.Build, Exe });
                }
            }
        }
#endif
        return Candidates;
    }

    bool LooksIntegratedGpu(const FString& Description)
    {
        if (Description.Contains(TEXT("Intel")))
        {
            // Dedicated Intel cards carry a model number: "Arc(TM) A770", "Arc(TM) B580", "Arc(TM) Pro A60".
            return !(Description.Contains(TEXT("Arc(TM) A")) || Description.Contains(TEXT("Arc(TM) B"))
                || Description.Contains(TEXT("Arc A")) || Description.Contains(TEXT("Arc B")) || Description.Contains(TEXT("Arc(TM) Pro")) || Description.Contains(TEXT("Arc Pro")));
        }
        // AMD APUs: "AMD Radeon(TM) Graphics", "AMD Radeon 780M Graphics", "Radeon(TM) Vega 8 Graphics".
        return Description.Contains(TEXT("Radeon")) && Description.TrimEnd().EndsWith(TEXT("Graphics"));
    }

    int32 PickGpu(const TArray<FUEAssistDeviceInfo>& Devices)
    {
        int32 Best = INDEX_NONE;
        bool bBestDedicated = false;
        for (int32 Index = 0; Index < Devices.Num(); ++Index)
        {
            const bool bDedicated = !LooksIntegratedGpu(Devices[Index].Description);
            if (Best == INDEX_NONE || (bDedicated && !bBestDedicated)
                || (bDedicated == bBestDedicated && Devices[Index].FreeMiB > Devices[Best].FreeMiB))
            {
                Best = Index;
                bBestDedicated = bDedicated;
            }
        }
        return Best;
    }
}
