#pragma once

#include "CoreMinimal.h"
#include "Core/UEAssistTuning.h"

enum class EUEAssistLlamaBuild : uint8
{
    // llama-server.exe chosen in the settings: replaces the builds shipped with the plugin.
    Custom,
    // ThirdParty/llama.cpp/win64-cuda: NVIDIA GPUs.
    Cuda,
    // ThirdParty/llama.cpp/win64-vulkan: any GPU (NVIDIA, AMD, Intel); used when the CUDA build sees no GPU.
    Vulkan
};

struct FUEAssistLlamaCandidate
{
    EUEAssistLlamaBuild Build = EUEAssistLlamaBuild::Custom;
    FString ExePath;
};

/**
 * The plugin runs llama.cpp from ThirdParty/llama.cpp (official builds installed by Tools/Get-LlamaCpp.ps1).
 * A llama-server.exe set in the settings is used instead; when it is missing (drive unplugged...), the shipped builds take over.
 */
namespace UEAssist::LlamaBuilds
{
    // <plugin>/ThirdParty/llama.cpp, empty when the plugin is not found.
    UEASSISTEDITOR_API FString GetBundledRoot();
    UEASSISTEDITOR_API const TCHAR* Label(EUEAssistLlamaBuild Build);

    // Builds to try, in order: the custom executable alone when it exists, otherwise the shipped CUDA then Vulkan builds.
    // Game thread (reads the plugin location).
    UEASSISTEDITOR_API TArray<FUEAssistLlamaCandidate> GetCandidates(const FString& CustomExe);
    UEASSISTEDITOR_API TArray<FUEAssistLlamaCandidate> GetCandidates(const FString& CustomExe, const FString& BundledRoot);

    // Integrated GPUs (Intel UHD/Iris, AMD Radeon Graphics...) report shared system memory as their VRAM.
    UEASSISTEDITOR_API bool LooksIntegratedGpu(const FString& Description);
    // GPU the offload is computed for: llama.cpp skips integrated GPUs when a dedicated one exists, so a dedicated GPU
    // comes first, then the most free VRAM. INDEX_NONE when the list is empty.
    UEASSISTEDITOR_API int32 PickGpu(const TArray<FUEAssistDeviceInfo>& Devices);

    // Vision projector of a model: the explicit file when it exists, otherwise the mmproj*.gguf of the model folder
    // whose name matches the model best. Empty when there is none.
    UEASSISTEDITOR_API FString FindProjector(const FString& ModelPath, const FString& ExplicitPath);
    // Best match among projector files for a model (names compared without "mmproj", separators and case).
    UEASSISTEDITOR_API FString PickProjector(const FString& ModelPath, const TArray<FString>& Projectors);
    UEASSISTEDITOR_API bool IsProjectorFile(const FString& Path);
}
