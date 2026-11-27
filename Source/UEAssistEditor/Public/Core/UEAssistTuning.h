#pragma once

#include "CoreMinimal.h"
#include "Core/UEAssistGguf.h"
#include "UEAssistSettings.h"

struct FUEAssistDeviceInfo
{
    FString Name;
    FString Description;
    int64 TotalMiB = 0;
    int64 FreeMiB = 0;
};

/** Options supported by the installed llama-server build, read from its --help output. */
struct FUEAssistServerCaps
{
    bool bIsServer = false;
    bool bListDevices = false;
    bool bLogFile = false;
    bool bNoUi = false;
    bool bNoWebUi = false;
    bool bReasoningBudget = false;
    bool bKvCacheType = false;
    bool bFlashAttnValue = false;
    bool bFlashAttnFlag = false;
    bool bFitTarget = false;
};

struct FUEAssistTuningInput
{
    FUEAssistGgufInfo Model;
    bool bDevicesProbed = false;
    bool bHasGpu = false;
    FUEAssistDeviceInfo Gpu;
    // VRAM used by other applications (Unreal, browser...) that llama.cpp cannot see on Windows (WDDM): added to the --fit margin.
    int64 OtherProcessesMiB = 0;
    EUEAssistPerformanceProfile Profile = EUEAssistPerformanceProfile::Balanced;
    float MarginGB = 1.5f;
    int32 GpuLayersOverride = -1;
    int32 ContextOverride = 0;
    int32 ThreadsOverride = 0;
    int32 PhysicalCores = 4;
    FUEAssistServerCaps Caps;
    int32 FallbackLevel = 0;
};

struct FUEAssistTuning
{
    int32 ContextSize = 4096;
    // Value passed with -ngl; -1 means the option is not passed.
    int32 GpuLayers = -1;
    // Result of our own formula; -1 when free VRAM is unknown.
    int32 EstimatedGpuLayers = -1;
    int32 TotalLayers = 0;
    bool bUseFit = false;
    int32 FitTargetMiB = 0;
    FString KvCacheType = TEXT("f16");
    bool bForceFlashAttention = false;
    int32 Threads = 1;
    TArray<FString> Reasons;
    FString Advice;
};

namespace UEAssist::Tuning
{
    constexpr int32 MaxFallbackLevel = 4;

    UEASSISTEDITOR_API FUEAssistServerCaps ParseHelp(const FString& HelpText);
    // True when the help text lists this exact option (not merely a longer option that starts with it).
    UEASSISTEDITOR_API bool HasOption(const FString& HelpText, const FString& Option);
    UEASSISTEDITOR_API TArray<FUEAssistDeviceInfo> ParseListDevices(const FString& Output);
    // Output of: nvidia-smi --query-gpu=name,memory.total,memory.free --format=csv,noheader,nounits
    // Unlike --list-devices on Windows, it reports the free VRAM of the whole GPU (all processes).
    UEASSISTEDITOR_API TArray<FUEAssistDeviceInfo> ParseNvidiaSmi(const FString& Output);
    UEASSISTEDITOR_API int32 ProfileContext(EUEAssistPerformanceProfile Profile);
    UEASSISTEDITOR_API double KvBytesPerElement(const FString& CacheType);

    /**
     * Offload formula:
     *   budget   = free VRAM - Unreal margin - compute buffers (350 MiB + 0.03 MiB per context token)
     *   per layer = average layer size + KV cache per layer (2 x kv_heads x head_dim x bytes x context)
     *   layers   = clamp(floor(budget / per layer), 0, block_count)
     * Fallback levels after an out-of-memory load: 1 halves the context, 2 quantizes the KV cache,
     * 3 removes 25% of the GPU layers, 4 runs on CPU only.
     */
    UEASSISTEDITOR_API FUEAssistTuning Compute(const FUEAssistTuningInput& Input);

    // bDisableThinking adds --reasoning-budget 0 so reasoning models answer directly.
    UEASSISTEDITOR_API FString BuildServerArguments(const FUEAssistTuning& Tuning, const FUEAssistServerCaps& Caps, const FString& ModelPath, int32 Port, const FString& LogFile, bool bDisableThinking);

    UEASSISTEDITOR_API bool ParseOffloadedLayers(const FString& LogText, int32& OutOffloaded, int32& OutTotal);
    UEASSISTEDITOR_API bool LooksLikeOutOfMemory(const FString& LogText);

    // timeout = max_tokens / measured tokens-per-second x 1.5 + 60 s, clamped to [60, MaxSeconds].
    UEASSISTEDITOR_API float RequestTimeout(int32 MaxTokens, double TokensPerSecond, float MaxSeconds);
}
