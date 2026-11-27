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
    bool bMmproj = false;
    bool bApiKey = false;
    // Speculative decoding with a draft model, current option names (--spec-draft-model, --spec-draft-ngl,
    // --spec-draft-n-max). Older builds named them differently (-md, --draft-max, now removed): not used there.
    bool bSpecDraft = false;
    // KV cache type of the draft context (--spec-draft-type-k / --spec-draft-type-v).
    bool bSpecDraftCacheType = false;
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
    // VRAM taken next to the model, such as a vision projector (mmproj): removed from the layer budget.
    int64 ExtraGpuMiB = 0;
    // VRAM reserved for a speculative-decoding draft model (weights, KV cache, buffers): removed from the layer estimate,
    // like the projector (--fit measures both itself). 0 = no draft.
    int64 DraftGpuMiB = 0;
    // Free system RAM when the model is loaded (0 = unknown). Weights that fit neither in VRAM nor in RAM are read
    // from the disk through the memory-mapped file: it works, but slowly.
    int64 FreeRamMiB = 0;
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
    // Where the weights go (MiB) and the speed it gives (generation, tokens per second; 0 = unknown).
    double GpuMiB = 0.0;
    double RamMiB = 0.0;
    double DiskMiB = 0.0;
    double EstimatedTokensPerSecond = 0.0;
    // Slow but working: part of the model read from the disk, or under 2 tokens per second. Never a reason to refuse.
    bool bSlow = false;
    // "~1.4 tok/s ; une réponse de 300 tokens ≈ 3 min 30 s".
    FString SpeedSummary;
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
    // Compute buffers of the model: 350 MiB + 0.03 MiB per context token (one formula for the offload and the draft check).
    UEASSISTEDITOR_API double ComputeBufferMiB(int32 ContextSize);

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
    // ProjectorPath (optional) loads a vision projector with --mmproj.
    // ApiKey (optional) requires that key on every request (--api-key), so other programs cannot use the local server.
    // DraftPath + DraftMax (optional) add speculative decoding: the draft fully on the GPU (its VRAM is in the --fit
    // margin through FUEAssistTuningInput::DraftGpuMiB), DraftMax tokens per step, its KV cache typed like the model's.
    UEASSISTEDITOR_API FString BuildServerArguments(const FUEAssistTuning& Tuning, const FUEAssistServerCaps& Caps, const FString& ModelPath, int32 Port, const FString& LogFile, bool bDisableThinking, const FString& ProjectorPath = FString(), const FString& ApiKey = FString(), const FString& DraftPath = FString(), int32 DraftMax = 0);

    // ModelBlocks > 0 (a draft model is loaded too): the last line of the model itself (blocks + output layer).
    UEASSISTEDITOR_API bool ParseOffloadedLayers(const FString& LogText, int32& OutOffloaded, int32& OutTotal, int32 ModelBlocks = 0);
    UEASSISTEDITOR_API bool LooksLikeOutOfMemory(const FString& LogText);
    // Clear explanation for a known load failure in the llama-server log (model too recent for this llama.cpp,
    // corrupt or partial file...); empty when the log shows none.
    UEASSISTEDITOR_API FString DescribeLoadFailure(const FString& LogText);
    // Parameter count in billions from a GGUF size label or a file name ("9B", "Qwen3-0.6B-Q4", "8x7B" -> 56); 0 when unknown.
    UEASSISTEDITOR_API double ParseBillions(const FString& Text);

    // Generation speed from where the weights are: each token reads the active weights once, from VRAM (~150 GB/s),
    // RAM (~16 GB/s, CPU-bound) or the disk (~1 GB/s, memory-mapped file). MoE models only read the active experts.
    UEASSISTEDITOR_API double EstimateTokensPerSecond(const FUEAssistGgufInfo& Model, double GpuMiB, double RamMiB, double DiskMiB);
    // "45 s", "3 min 30 s", "1 h 05 min".
    UEASSISTEDITOR_API FString FormatDuration(double Seconds);
    // timeout = max_tokens / measured tokens-per-second x 1.5 + 60 s, clamped to [60, MaxSeconds].
    UEASSISTEDITOR_API float RequestTimeout(int32 MaxTokens, double TokensPerSecond, float MaxSeconds);
}
