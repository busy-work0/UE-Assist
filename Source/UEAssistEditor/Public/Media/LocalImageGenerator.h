#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Media/UEAssistMediaTypes.h"
#include "UEAssistTypes.h"

class FLocalLlamaServer;
class FUEAssistResourceGovernor;

/** Settings of one local image generation, read from UUEAssistSettings (kept apart for tests). */
struct FUEAssistImageSettings
{
    FString Exe;
    FString Model;
    FString DiffusionModel;
    FString Vae;
    FString ClipL;
    FString T5;
    FString Llm;
    int32 Width = 512;
    int32 Height = 512;
    int32 Steps = 20;
    float CfgScale = 7.0f;
    FString Sampler;
    FString NegativePrompt;
    bool bOffloadToCpu = false;
    float TimeoutSeconds = 1800.0f;
    // Memory fallback after an out-of-memory failure: 1 weights in RAM, 2 + text encoders and VAE on the CPU, 3 all on the CPU.
    // Slower at each level, but the image is produced.
    int32 MemoryLevel = 0;
};

/**
 * Local image generation with stable-diffusion.cpp (sd-cli): Stable Diffusion 1.x/2.x, SDXL, SD3, Flux, Qwen-Image,
 * Z-Image... One process per image; the local text model can be unloaded first to free the VRAM. Game thread only.
 */
class UEASSISTEDITOR_API FLocalImageGenerator : public TSharedFromThis<FLocalImageGenerator>
{
public:
    void Initialize(TSharedPtr<FLocalLlamaServer> InServer, TSharedPtr<FUEAssistResourceGovernor> InGovernor);
    void Shutdown();

    bool IsConfigured(FString& OutReason) const { return CheckSetup(OutReason); }
    // sd-cli installed and an image model chosen.
    static bool CheckSetup(FString& OutReason);
    void GenerateAsync(const FString& Prompt, int32 Seed, FUEAssistStatusCallback OnStatus, FUEAssistMediaCallback OnDone);
    void Cancel();
    bool IsBusy() const { return bBusy; }

    // <plugin>/ThirdParty/stable-diffusion.cpp
    static FString GetBundledRoot();
    // The custom sd-cli.exe when it exists, otherwise the plugin's CUDA then Vulkan build. Empty when none is installed.
    static FString FindExecutable(const FString& CustomExe);
    static FUEAssistImageSettings ReadSettings();
    static FString BuildArguments(const FUEAssistImageSettings& Settings, const FString& Prompt, int32 Seed, const FString& OutputPath, const FString& Backend);
    // sd-cli --list-devices: the dedicated GPU when several GPUs are listed (an integrated GPU may come first), else empty.
    static FString PickBackend(const FString& ListDevicesOutput);
    // Last "| step/total" progress mark of the sd-cli output.
    static bool ParseProgress(const FString& Text, int32& OutStep, int32& OutTotal);

private:
    void Launch(const FString& Backend);
    void ClosePipesAndProcess();
    // Key of the measured durations and memory levels: model, size and steps.
    FString MeasureKey() const;
    bool Tick(float DeltaTime);
    void Finish(FUEAssistMediaResult&& Result);
    void SetStatus(const FString& Text);

    TSharedPtr<FLocalLlamaServer> Server;
    TSharedPtr<FUEAssistResourceGovernor> Governor;

    bool bBusy = false;
    uint64 JobGeneration = 0;
    FUEAssistImageSettings Job;
    FString JobPrompt;
    int32 JobSeed = 0;
    FString OutputPath;
    FString Output;
    FString LastStatus;
    double StartTime = 0.0;
    FProcHandle Process;
    void* ReadPipe = nullptr;
    void* WritePipe = nullptr;
    FTSTicker::FDelegateHandle Ticker;
    FUEAssistStatusCallback OnStatus;
    FUEAssistMediaCallback OnDone;
    // --list-devices result per executable (probing starts the GPU backends: a few seconds).
    TMap<FString, FString> BackendCache;
    FString JobBackend;
    // Measured duration of the last image (seconds) and the memory level that worked, per MeasureKey().
    TMap<FString, double> MeasuredSeconds;
    TMap<FString, int32> WorkingMemoryLevel;
};
