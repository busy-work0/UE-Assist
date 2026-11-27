#pragma once

#include "CoreMinimal.h"
#include "Async/Future.h"
#include "Containers/Ticker.h"
#include "Core/UEAssistTuning.h"
#include "Interfaces/IHttpRequest.h"

enum class EUEAssistServerState : uint8
{
    Stopped,
    Preparing,
    Loading,
    Ready,
    Failed
};

struct FUEAssistServerStatus
{
    EUEAssistServerState State = EUEAssistServerState::Stopped;
    FString ModelPath;
    // llama.cpp build running the model: "CUDA", "Vulkan" (shipped with the plugin) or "personnalisé".
    FString Build;
    FUEAssistGgufInfo Model;
    FUEAssistTuning Tuning;
    // Vision projector loaded with the model (mmproj): the model can read images.
    bool bVision = false;
    FString ProjectorPath;
    // Speculative decoding: draft model loaded with the model (empty: none), tokens drafted per step (--spec-draft-n-max),
    // expected speedup, and the drafted / accepted tokens llama-server reported since the load.
    FString DraftPath;
    int32 DraftMax = 0;
    double DraftSpeedup = 1.0;
    int64 DraftedTokens = 0;
    int64 AcceptedDraftTokens = 0;
    // Required on every request when not empty (random per launch, never logged).
    FString ApiKey;
    bool bHasGpu = false;
    // Free VRAM comes from nvidia-smi (whole GPU) rather than from llama.cpp's per-process view.
    bool bGlobalVram = false;
    FUEAssistDeviceInfo Gpu;
    int32 ActualGpuLayers = -1;
    int32 ActualTotalLayers = 0;
    // VRAM taken by the loaded model: free VRAM before loading minus free VRAM once ready.
    int64 ModelVramMiB = -1;
    int32 Port = 0;
    int32 FallbackLevel = 0;
    double LastLoadSeconds = 0.0;
    double LastTokensPerSecond = 0.0;
    FString LastError;
};

/**
 * Owns the llama-server process: one model loaded at a time, tuned from the GGUF header and the free VRAM,
 * retried with lighter settings after an out-of-memory load. Game thread only (hardware probing runs on a worker).
 */
class UEASSISTEDITOR_API FLocalLlamaServer : public TSharedFromThis<FLocalLlamaServer>
{
public:
    using FReadyCallback = TFunction<void(bool /*bReady*/, const FString& /*Error*/)>;

    void EnsureReady(const FString& ModelPath, FReadyCallback OnReady);
    void Stop(const FString& Reason);
    void Shutdown();

    bool IsReadyFor(const FString& ModelPath);
    bool IsActive() const;
    bool HoldsGpuMemory() const;
    FString GetBaseUrl() const;
    const FUEAssistServerStatus& GetStatus() const { return Status; }
    void ReportTokensPerSecond(double TokensPerSecond);
    // Timings of one answer (draft_n, draft_n_accepted): status line, and the acceptance learned for this pair of files.
    void ReportDraftAcceptance(int32 Drafted, int32 Accepted);
    FString DescribeStatus() const;

    static FString GetServerLogPath();
    // Empty when llama-server and the model can be launched.
    static FString ValidateSetup(const FString& ModelPath);

    struct FPrepared;

private:
    void BeginPrepare(const FString& ModelPath, int32 FallbackLevel);
    void OnPrepared(uint64 PrepareGeneration, TSharedPtr<FPrepared> Prepared);
    bool TickHealth(float DeltaTime);
    void OnHealthy();
    void MeasureModelVram();
    void OnLaunchFailed(const FString& Error, bool bMayBeOutOfMemory);
    void CompletePending(bool bReady, const FString& Error);
    void StopHealthChecks();
    void KillProcess();
    bool IsProcessAlive();
    void WriteStateFile() const;
    FString ComputeSignature(const FString& ModelPath) const;

    FUEAssistServerStatus Status;
    FString Signature;
    TArray<FReadyCallback> Pending;
    FProcHandle Process;
    uint32 ProcessId = 0;
    uint64 Generation = 0;
    double LaunchStartTime = 0.0;
    FTSTicker::FDelegateHandle HealthTicker;
    TSharedPtr<IHttpRequest, ESPMode::ThreadSafe> HealthRequest;
    TFuture<void> PrepareTask;
    TFuture<void> VramTask;
    FString ExePath;
    // Bundled builds skipped after a crash at load (e.g. CUDA build on a GPU its driver does not support): Vulkan is tried next.
    int32 SkippedBuilds = 0;
    // The projector made the load fail (wrong model, too recent): the model runs without vision until the next change.
    bool bSkipProjector = false;
    // The draft model made the load fail or squeezed the model: no speculative decoding until the next change.
    bool bSkipDraft = false;
    // Slow models the user agreed to load during this session (path).
    TSet<FString> AcceptedSlowModels;
    bool bShuttingDown = false;
};
