#include "AI/LocalLlamaServer.h"

#include "AI/UEAssistLlamaBuilds.h"
#include "Async/Async.h"
#include "Core/UEAssistJson.h"
#include "Core/UEAssistProcess.h"
#include "Core/UEAssistSpeculative.h"
#include "UEAssistSettings.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "HttpModule.h"
#include "Interfaces/IHttpResponse.h"
#include "IPAddress.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Runtime/UEAssistConfirm.h"
#include "Runtime/UEAssistRunLogger.h"
#include "Misc/App.h"
#include "Misc/Guid.h"
#include "SocketSubsystem.h"
#include "Sockets.h"

namespace
{
    struct FLaunchSettings
    {
        // Builds to try, in order (UEAssist::LlamaBuilds::GetCandidates).
        TArray<FUEAssistLlamaCandidate> Candidates;
        // Shown first among the tuning reasons (e.g. a custom llama-server that is no longer found).
        FString SetupNote;
        int32 Port = 8089;
        EUEAssistPerformanceProfile Profile = EUEAssistPerformanceProfile::Balanced;
        float MarginGB = 1.5f;
        int32 GpuLayersOverride = -1;
        int32 ContextOverride = 0;
        int32 ThreadsOverride = 0;
        bool bDisableThinking = true;
        FString Signature;
        // Vision projector to load with the model (empty: none).
        FString ProjectorPath;
        // Random key for this launch (used when llama-server supports --api-key).
        FString ApiKey;
        // Speculative decoding allowed (setting Auto, no draft failure during this load), where else to look for a draft
        // (recent models, read on the game thread), and what earlier sessions learned about each pair.
        bool bSpeculative = false;
        TArray<FString> RecentModels;
        TMap<FString, FUEAssistDraftRecord> DraftRecords;
    };

    FString GetStateFilePath()
    {
        return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("UE_ASSIST"), TEXT("llama-server-state.json"));
    }

    FString ReadSharedFile(const FString& Path)
    {
        FString Text;
        FFileHelper::LoadFileToString(Text, *Path, FFileHelper::EHashOptions::None, FILEREAD_AllowWrite);
        return Text;
    }

    FString LogTail(int32 MaxChars)
    {
        const FString Text = ReadSharedFile(FLocalLlamaServer::GetServerLogPath());
        return Text.Len() > MaxChars ? Text.Right(MaxChars) : Text;
    }

    bool IsPortFree(int32 Port)
    {
        ISocketSubsystem* Sockets = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
        if (!Sockets)
        {
            return true;
        }
        FSocket* Socket = Sockets->CreateSocket(NAME_Stream, TEXT("UEAssistPortProbe"), false);
        if (!Socket)
        {
            return true;
        }
        TSharedRef<FInternetAddr> Address = Sockets->CreateInternetAddr();
        bool bValid = false;
        Address->SetIp(TEXT("127.0.0.1"), bValid);
        Address->SetPort(Port);
        const bool bFree = Socket->Bind(*Address);
        Socket->Close();
        Sockets->DestroySocket(Socket);
        return bFree;
    }

    bool SameExecutable(uint32 Pid, const FString& ExePath)
    {
        const FString Running = FPaths::GetCleanFilename(FPlatformProcess::GetApplicationName(Pid));
        return !Running.IsEmpty() && Running.Equals(FPaths::GetCleanFilename(ExePath), ESearchCase::IgnoreCase);
    }

    FString NvidiaSmiPath()
    {
#if PLATFORM_WINDOWS
        const FString Path = FPaths::Combine(FPlatformMisc::GetEnvironmentVariable(TEXT("SystemRoot")), TEXT("System32"), TEXT("nvidia-smi.exe"));
#else
        const FString Path = TEXT("/usr/bin/nvidia-smi");
#endif
        return FPaths::FileExists(Path) ? Path : FString();
    }

    // Free VRAM of the whole GPU (every process, Unreal included), or -1 when nvidia-smi is unavailable.
    // On Windows, llama.cpp's own view (--list-devices, --fit) ignores memory held by other processes.
    int64 QueryGlobalFreeMiB(const FString& GpuDescription)
    {
        const FString Smi = NvidiaSmiPath();
        if (Smi.IsEmpty())
        {
            return -1;
        }
        int32 ReturnCode = 0;
        FString Out;
        FString Err;
        if (!UEAssist::Process::ExecWithTimeout(Smi, TEXT("--query-gpu=name,memory.total,memory.free --format=csv,noheader,nounits"), FString(), 15.0, ReturnCode, Out) || ReturnCode != 0)
        {
            return -1;
        }
        const TArray<FUEAssistDeviceInfo> Devices = UEAssist::Tuning::ParseNvidiaSmi(Out);
        for (const FUEAssistDeviceInfo& Device : Devices)
        {
            if (!GpuDescription.IsEmpty() && (GpuDescription.Contains(Device.Description) || Device.Description.Contains(GpuDescription)))
            {
                return Device.FreeMiB;
            }
        }
        // A single NVIDIA card whose name differs between tools; never applied to an Intel/AMD device.
        return Devices.Num() == 1 && GpuDescription.Contains(TEXT("NVIDIA")) ? Devices[0].FreeMiB : -1;
    }
}

struct FLocalLlamaServer::FPrepared
{
    bool bOk = false;
    FString Error;
    FString ExePath;
    FString Build;
    FString Arguments;
    int32 Port = 0;
    int32 FallbackLevel = 0;
    FUEAssistGgufInfo Model;
    FString ProjectorPath;
    FString ApiKey;
    // Speculative decoding: draft model, tokens drafted per step, expected gain (empty path: none).
    FString DraftPath;
    int32 DraftMax = 0;
    double DraftSpeedup = 1.0;
    bool bHasGpu = false;
    bool bGlobalVram = false;
    FUEAssistDeviceInfo Gpu;
    FUEAssistTuning Tuning;
    bool bAdopt = false;
    uint32 AdoptPid = 0;
    int32 AdoptGpuLayers = -1;
    int32 AdoptTotalLayers = 0;
};

namespace
{
    struct FBuildProbe
    {
        FUEAssistServerCaps Caps;
        bool bDevicesProbed = false;
        TArray<FUEAssistDeviceInfo> Devices;
    };

    // Options and GPUs of one llama-server build (worker thread).
    FBuildProbe ProbeBuild(const FString& ExePath)
    {
        FBuildProbe Probe;
        int32 ReturnCode = 0;
        FString Out;
        FString Err;
        // Time limits: a build that hangs (broken driver...) is skipped instead of blocking the preparation.
        UEAssist::Process::ExecWithTimeout(ExePath, TEXT("--help"), FPaths::GetPath(ExePath), 30.0, ReturnCode, Out);
        Probe.Caps = UEAssist::Tuning::ParseHelp(Out + TEXT("\n") + Err);
        if (Probe.Caps.bIsServer && Probe.Caps.bListDevices)
        {
            FString DevicesOut;
            FString DevicesErr;
            int32 DevicesCode = 0;
            if (UEAssist::Process::ExecWithTimeout(ExePath, TEXT("--list-devices"), FPaths::GetPath(ExePath), 90.0, DevicesCode, DevicesOut))
            {
                Probe.bDevicesProbed = true;
                Probe.Devices = UEAssist::Tuning::ParseListDevices(DevicesOut + TEXT("\n") + DevicesErr);
            }
        }
        return Probe;
    }

    // Runs on a worker thread: picks the llama.cpp build, probes the GPU, reads the GGUF header and computes the launch line.
    TSharedPtr<FLocalLlamaServer::FPrepared> PrepareLaunch(const FLaunchSettings& Settings, const FString& ModelPath, int32 FallbackLevel)
    {
        TSharedPtr<FLocalLlamaServer::FPrepared> Result = MakeShared<FLocalLlamaServer::FPrepared>();
        Result->FallbackLevel = FallbackLevel;
        if (Settings.Candidates.IsEmpty())
        {
            Result->Error = TEXT("llama-server introuvable : ni llama.cpp dans le plugin (ThirdParty/llama.cpp, à installer avec Tools/Get-LlamaCpp.ps1), ni chemin valide dans les réglages.");
            return Result;
        }

        // The first build that sees a GPU runs the model (CUDA before Vulkan); when none does, the first one that starts (CPU).
        int32 Chosen = INDEX_NONE;
        FBuildProbe Probe;
        for (int32 Index = 0; Index < Settings.Candidates.Num(); ++Index)
        {
            FBuildProbe Candidate = ProbeBuild(Settings.Candidates[Index].ExePath);
            if (!Candidate.Caps.bIsServer)
            {
                continue;
            }
            if (Chosen == INDEX_NONE || (Probe.Devices.IsEmpty() && !Candidate.Devices.IsEmpty()))
            {
                Chosen = Index;
                Probe = MoveTemp(Candidate);
            }
            if (!Probe.Devices.IsEmpty())
            {
                break;
            }
        }
        if (Chosen == INDEX_NONE)
        {
            if (Settings.Candidates[0].Build == EUEAssistLlamaBuild::Custom)
            {
                Result->Error = TEXT("L'exécutable choisi n'est pas llama-server (options --host/--port absentes). Choisis llama-server.exe, pas llama-cli.exe.");
            }
            else
            {
                Result->Error = TEXT("Le llama.cpp du plugin ne démarre pas (dossier ThirdParty/llama.cpp incomplet ? relance Tools/Get-LlamaCpp.ps1).");
            }
            return Result;
        }
        const FUEAssistLlamaCandidate& Build = Settings.Candidates[Chosen];
        const FUEAssistServerCaps& Caps = Probe.Caps;
        Result->ExePath = Build.ExePath;
        Result->Build = UEAssist::LlamaBuilds::Label(Build.Build);

        // A server left running by a previous editor session is reused when its configuration is identical.
        FString StateText;
        if (FallbackLevel == 0 && FFileHelper::LoadFileToString(StateText, *GetStateFilePath()))
        {
            const TSharedPtr<FJsonObject> State = UEAssist::Json::Parse(StateText);
            const uint32 Pid = State.IsValid() ? static_cast<uint32>(State->GetIntegerField(TEXT("pid"))) : 0;
            if (Pid != 0 && FPlatformProcess::IsApplicationRunning(Pid) && SameExecutable(Pid, Build.ExePath))
            {
                if (State->GetStringField(TEXT("signature")) == Settings.Signature)
                {
                    Result->bOk = true;
                    Result->bAdopt = true;
                    Result->AdoptPid = Pid;
                    Result->Port = State->GetIntegerField(TEXT("port"));
                    Result->AdoptGpuLayers = State->GetIntegerField(TEXT("gpu_layers"));
                    Result->AdoptTotalLayers = State->GetIntegerField(TEXT("total_layers"));
                    Result->Tuning.ContextSize = State->GetIntegerField(TEXT("context"));
                    Result->Tuning.KvCacheType = State->GetStringField(TEXT("kv_cache"));
                    Result->Tuning.TotalLayers = Result->AdoptTotalLayers;
                    Result->Model = UEAssist::Gguf::ReadInfo(ModelPath);
                    State->TryGetStringField(TEXT("projector"), Result->ProjectorPath);
                    State->TryGetStringField(TEXT("api_key"), Result->ApiKey);
                    State->TryGetStringField(TEXT("draft"), Result->DraftPath);
                    State->TryGetNumberField(TEXT("draft_max"), Result->DraftMax);
                    FString RunningBuild;
                    if (State->TryGetStringField(TEXT("build"), RunningBuild) && !RunningBuild.IsEmpty())
                    {
                        Result->Build = RunningBuild;
                    }
                    return Result;
                }
                FProcHandle Stale = FPlatformProcess::OpenProcess(Pid);
                if (Stale.IsValid())
                {
                    FPlatformProcess::TerminateProc(Stale, true);
                    // Its VRAM must be released before the free memory is measured below.
                    for (int32 Wait = 0; Wait < 50 && FPlatformProcess::IsProcRunning(Stale); ++Wait)
                    {
                        FPlatformProcess::Sleep(0.1f);
                    }
                    FPlatformProcess::CloseProc(Stale);
                }
            }
            IFileManager::Get().Delete(*GetStateFilePath(), false, true, true);
        }

        FUEAssistTuningInput Input;
        Input.Caps = Caps;
        Input.Profile = Settings.Profile;
        Input.MarginGB = Settings.MarginGB;
        Input.GpuLayersOverride = Settings.GpuLayersOverride;
        Input.ContextOverride = Settings.ContextOverride;
        Input.ThreadsOverride = Settings.ThreadsOverride;
        Input.PhysicalCores = FPlatformMisc::NumberOfCores();
        Input.FreeRamMiB = static_cast<int64>(FPlatformMemory::GetStats().AvailablePhysical / (1024 * 1024));
        Input.FallbackLevel = FallbackLevel;

        Input.bDevicesProbed = Probe.bDevicesProbed;
        const int32 GpuIndex = UEAssist::LlamaBuilds::PickGpu(Probe.Devices);
        if (GpuIndex != INDEX_NONE)
        {
            Input.bHasGpu = true;
            Input.Gpu = Probe.Devices[GpuIndex];
        }

        if (Input.bHasGpu)
        {
            const int64 GlobalFree = QueryGlobalFreeMiB(Input.Gpu.Description);
            if (GlobalFree >= 0)
            {
                Input.OtherProcessesMiB = FMath::Max<int64>(0, Input.Gpu.FreeMiB - GlobalFree);
                Input.Gpu.FreeMiB = GlobalFree;
                Result->bGlobalVram = true;
            }
        }

        Input.Model = UEAssist::Gguf::ReadInfo(ModelPath);
        Result->Model = Input.Model;
        FString ProjectorNote;
        if (!Settings.ProjectorPath.IsEmpty())
        {
            if (Caps.bMmproj)
            {
                Result->ProjectorPath = Settings.ProjectorPath;
                if (Input.bHasGpu)
                {
                    Input.ExtraGpuMiB = IFileManager::Get().FileSize(*Settings.ProjectorPath) / (1024 * 1024);
                }
            }
            else
            {
                ProjectorNote = TEXT("Projecteur vision trouvé, mais ce llama-server ne gère pas --mmproj : vision désactivée (mets llama.cpp à jour).");
            }
        }
        // Speculative decoding: a small model of the same vocabulary drafts tokens the model checks in one pass. Only when it
        // fits next to the whole model; its VRAM then joins the layer budget and the --fit margin. Headers are read only
        // when a draft could be used (see UEAssist::Speculative::Plan).
        FUEAssistDraftPlan Draft;
        if (Settings.bSpeculative)
        {
            Draft = UEAssist::Speculative::Plan(Input, ModelPath, !Result->ProjectorPath.IsEmpty(),
                [&ModelPath, &Input, &Settings]() { return UEAssist::Speculative::FindCandidates(ModelPath, Input.Model.FileSize, Settings.RecentModels); },
                Settings.DraftRecords);
            if (Draft.IsEnabled())
            {
                Input.DraftGpuMiB = Draft.GpuMiB;
                Result->DraftPath = Draft.DraftPath;
                Result->DraftMax = Draft.DraftMax;
                Result->DraftSpeedup = Draft.Speedup;
            }
        }
        Result->bHasGpu = Input.bHasGpu;
        Result->Gpu = Input.Gpu;
        Result->Tuning = UEAssist::Tuning::Compute(Input);
        if (!Input.Model.bValid)
        {
            Result->Tuning.Reasons.Add(FString::Printf(TEXT("En-tête GGUF illisible (%s) : réglages par défaut."), *Input.Model.Error));
        }

        // Which build runs the model, and why: shown first among the reasons.
        FString BuildReason;
        if (Build.Build == EUEAssistLlamaBuild::Custom)
        {
            BuildReason = FString::Printf(TEXT("llama-server personnalisé : %s."), *Build.ExePath);
        }
        else if (!Input.bHasGpu)
        {
            BuildReason = TEXT("llama.cpp intégré : aucun GPU vu par les builds CUDA et Vulkan, calcul sur le CPU.");
        }
        else if (Chosen > 0)
        {
            BuildReason = FString::Printf(TEXT("llama.cpp intégré : build %s (le build CUDA ne voit aucun GPU ou ne démarre pas)."), *Result->Build);
        }
        else
        {
            BuildReason = FString::Printf(TEXT("llama.cpp intégré : build %s."), *Result->Build);
        }
        for (const FUEAssistDeviceInfo& Device : Probe.Devices)
        {
            if (Input.bHasGpu && Device.Name != Input.Gpu.Name && UEAssist::LlamaBuilds::LooksIntegratedGpu(Device.Description))
            {
                BuildReason += FString::Printf(TEXT(" GPU intégré %s laissé de côté, comme le fait llama.cpp."), *Device.Description);
            }
        }
        Result->Tuning.Reasons.Insert(BuildReason, 0);
        if (!ProjectorNote.IsEmpty())
        {
            Result->Tuning.Reasons.Add(ProjectorNote);
        }
        if (!Draft.Reason.IsEmpty())
        {
            Result->Tuning.Reasons.Add(Draft.Reason);
        }
        if (!Settings.SetupNote.IsEmpty())
        {
            Result->Tuning.Reasons.Insert(Settings.SetupNote, 0);
        }

        for (int32 Candidate = Settings.Port; Candidate < Settings.Port + 20; ++Candidate)
        {
            if (IsPortFree(Candidate))
            {
                Result->Port = Candidate;
                break;
            }
        }
        if (Result->Port == 0)
        {
            Result->Error = FString::Printf(TEXT("Aucun port libre entre %d et %d."), Settings.Port, Settings.Port + 19);
            return Result;
        }

        Result->ApiKey = Caps.bApiKey ? Settings.ApiKey : FString();
        Result->Arguments = UEAssist::Tuning::BuildServerArguments(Result->Tuning, Caps, ModelPath, Result->Port, FLocalLlamaServer::GetServerLogPath(), Settings.bDisableThinking, Result->ProjectorPath, Result->ApiKey, Result->DraftPath, Result->DraftMax);
        Result->bOk = true;
        return Result;
    }
}

FString FLocalLlamaServer::GetServerLogPath()
{
    return FPaths::ConvertRelativePathToFull(FPaths::Combine(FUEAssistRunLogger::GetLogDir(), TEXT("llama-server.log")));
}

FString FLocalLlamaServer::ValidateSetup(const FString& ModelPath)
{
    const UUEAssistSettings* Settings = GetDefault<UUEAssistSettings>();
    const FString CustomExe = Settings->LlamaServerPath.FilePath.TrimStartAndEnd();
    if (UEAssist::LlamaBuilds::GetCandidates(CustomExe).IsEmpty())
    {
        if (CustomExe.IsEmpty())
        {
            return TEXT("llama.cpp introuvable dans le plugin (ThirdParty/llama.cpp) : lance Tools/Get-LlamaCpp.ps1 ou indique un llama-server.exe dans Paramètres du projet > Plugins > UE Assist > Local.");
        }
        return FString::Printf(TEXT("Chemin de llama-server invalide (« %s ») et llama.cpp intégré introuvable : Paramètres du projet > Plugins > UE Assist > Local."), *CustomExe);
    }
    if (ModelPath.IsEmpty() || !FPaths::FileExists(ModelPath))
    {
        return FString::Printf(TEXT("Modèle GGUF manquant ou introuvable (« %s ») : choisis-le dans le panneau (Parcourir...) ou les réglages."), *ModelPath);
    }
    return FString();
}

FString FLocalLlamaServer::ComputeSignature(const FString& ModelPath) const
{
    const UUEAssistSettings* Settings = GetDefault<UUEAssistSettings>();
    const FDateTime ModelTime = IFileManager::Get().GetTimeStamp(*ModelPath);
    // The builds that may run (path + file time): a replaced or updated llama-server is never mistaken for the running one.
    FString Builds;
    for (const FUEAssistLlamaCandidate& Candidate : UEAssist::LlamaBuilds::GetCandidates(Settings->LlamaServerPath.FilePath))
    {
        Builds += Candidate.ExePath + TEXT("@") + IFileManager::Get().GetTimeStamp(*Candidate.ExePath).ToString() + TEXT(";");
    }
    // The vision projector (found or chosen) is part of the configuration.
    const FString Projector = Settings->bEnableVision ? UEAssist::LlamaBuilds::FindProjector(ModelPath, Settings->VisionProjectorPath.FilePath) : FString();
    // The speculative setting is part of the configuration; the draft itself is chosen at load (reading headers on every
    // request would be too slow), so a new draft file is picked up at the next load.
    return FString::Printf(TEXT("%s|%s|%s|%lld|%s|%d|%.2f|%d|%d|%d|%d|%d"),
        *Builds,
        *Projector,
        *ModelPath,
        IFileManager::Get().FileSize(*ModelPath),
        *ModelTime.ToString(),
        static_cast<int32>(Settings->PerformanceProfile),
        Settings->UnrealVramMarginGB,
        Settings->GpuLayersOverride,
        Settings->ContextSizeOverride,
        Settings->ThreadsOverride,
        Settings->bLocalModelThinking ? 1 : 0,
        static_cast<int32>(Settings->SpeculativeMode));
}

bool FLocalLlamaServer::IsProcessAlive()
{
    return Process.IsValid() && FPlatformProcess::IsProcRunning(Process);
}

bool FLocalLlamaServer::IsReadyFor(const FString& ModelPath)
{
    return Status.State == EUEAssistServerState::Ready && Signature == ComputeSignature(ModelPath) && IsProcessAlive();
}

bool FLocalLlamaServer::IsActive() const
{
    return Status.State == EUEAssistServerState::Preparing || Status.State == EUEAssistServerState::Loading || Status.State == EUEAssistServerState::Ready;
}

bool FLocalLlamaServer::HoldsGpuMemory() const
{
    if (Status.State != EUEAssistServerState::Ready && Status.State != EUEAssistServerState::Loading)
    {
        return false;
    }
    if (Status.ModelVramMiB >= 0)
    {
        return Status.ModelVramMiB > 256;
    }
    if (Status.ActualGpuLayers >= 0)
    {
        return Status.ActualGpuLayers > 0;
    }
    return Status.Tuning.GpuLayers != 0 && (Status.bHasGpu || Status.Tuning.bUseFit);
}

FString FLocalLlamaServer::GetBaseUrl() const
{
    return FString::Printf(TEXT("http://127.0.0.1:%d"), Status.Port);
}

void FLocalLlamaServer::ReportTokensPerSecond(double TokensPerSecond)
{
    if (TokensPerSecond > 0.0)
    {
        Status.LastTokensPerSecond = TokensPerSecond;
    }
}

void FLocalLlamaServer::ReportDraftAcceptance(int32 Drafted, int32 Accepted)
{
    if (Drafted <= 0 || Status.DraftPath.IsEmpty() || Status.State != EUEAssistServerState::Ready)
    {
        return;
    }
    const int32 Kept = FMath::Clamp(Accepted, 0, Drafted);
    Status.DraftedTokens += Drafted;
    Status.AcceptedDraftTokens += Kept;
    // Learned per pair of files on this PC: the next load picks its draft length (or drops the draft) from it.
    UEAssist::Speculative::RecordAcceptance(Status.ModelPath, Status.DraftPath, Drafted, Kept, Status.DraftMax);
}

void FLocalLlamaServer::EnsureReady(const FString& ModelPath, FReadyCallback OnReady)
{
    check(IsInGameThread());

    if (bShuttingDown)
    {
        if (OnReady) { OnReady(false, TEXT("Arrêt de l'éditeur en cours.")); }
        return;
    }

    const FString NewSignature = ComputeSignature(ModelPath);
    if (Signature == NewSignature)
    {
        if (Status.State == EUEAssistServerState::Ready && IsProcessAlive())
        {
            if (OnReady) { OnReady(true, FString()); }
            return;
        }
        if (Status.State == EUEAssistServerState::Preparing || Status.State == EUEAssistServerState::Loading)
        {
            if (OnReady) { Pending.Add(MoveTemp(OnReady)); }
            return;
        }
    }

    if (IsActive())
    {
        Stop(TEXT("Rechargement avec un autre modèle ou d'autres réglages."));
    }
    else
    {
        KillProcess();
    }

    const FString SetupError = ValidateSetup(ModelPath);
    if (!SetupError.IsEmpty())
    {
        if (OnReady) { OnReady(false, SetupError); }
        return;
    }

    // The measured speed sizes the request timeout: it only carries over to the same model, and OnPrepared drops it
    // when the draft model changes (speculative decoding changes the speed).
    const bool bSameModel = Status.ModelPath == ModelPath;
    const double PreviousTokensPerSecond = bSameModel ? Status.LastTokensPerSecond : 0.0;
    const FString PreviousDraft = bSameModel ? Status.DraftPath : FString();
    Status = FUEAssistServerStatus();
    Status.LastTokensPerSecond = PreviousTokensPerSecond;
    Status.DraftPath = PreviousDraft;
    Status.ModelPath = ModelPath;
    Status.State = EUEAssistServerState::Preparing;
    Signature = NewSignature;
    SkippedBuilds = 0;
    bSkipProjector = false;
    bSkipDraft = false;
    if (OnReady) { Pending.Add(MoveTemp(OnReady)); }
    BeginPrepare(ModelPath, 0);
}

void FLocalLlamaServer::BeginPrepare(const FString& ModelPath, int32 FallbackLevel)
{
    const UUEAssistSettings* Settings = GetDefault<UUEAssistSettings>();
    const FString CustomExe = Settings->LlamaServerPath.FilePath.TrimStartAndEnd();
    FLaunchSettings Launch;
    Launch.Candidates = UEAssist::LlamaBuilds::GetCandidates(CustomExe);
    if (!CustomExe.IsEmpty() && (Launch.Candidates.IsEmpty() || Launch.Candidates[0].Build != EUEAssistLlamaBuild::Custom))
    {
        Launch.SetupNote = FString::Printf(TEXT("llama-server personnalisé introuvable (« %s ») : llama.cpp intégré au plugin utilisé."), *CustomExe);
    }
    if (SkippedBuilds > 0 && SkippedBuilds < Launch.Candidates.Num())
    {
        Launch.Candidates.RemoveAt(0, SkippedBuilds);
    }
    Launch.Port = Settings->ServerPort;
    Launch.Profile = Settings->PerformanceProfile;
    Launch.MarginGB = Settings->UnrealVramMarginGB;
    Launch.GpuLayersOverride = Settings->GpuLayersOverride;
    Launch.ContextOverride = Settings->ContextSizeOverride;
    Launch.ThreadsOverride = Settings->ThreadsOverride;
    Launch.bDisableThinking = !Settings->bLocalModelThinking;
    Launch.Signature = Signature;
    Launch.ApiKey = FGuid::NewGuid().ToString(EGuidFormats::Digits) + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    if (Settings->bEnableVision && !bSkipProjector)
    {
        Launch.ProjectorPath = UEAssist::LlamaBuilds::FindProjector(ModelPath, Settings->VisionProjectorPath.FilePath);
    }
    // Speculative decoding: allowed by the setting unless a draft already failed during this load. The draft is chosen on
    // the worker (it reads GGUF headers) from the model folder and the recent models.
    Launch.bSpeculative = Settings->SpeculativeMode == EUEAssistSpeculativeMode::Auto && !bSkipDraft;
    if (Launch.bSpeculative)
    {
        Launch.RecentModels = Settings->RecentModelPaths;
        Launch.DraftRecords = UEAssist::Speculative::LoadRecords();
    }

    Status.State = EUEAssistServerState::Preparing;
    Status.FallbackLevel = FallbackLevel;
    const uint64 PrepareGeneration = ++Generation;
    TWeakPtr<FLocalLlamaServer> WeakThis = AsShared();
    PrepareTask = Async(EAsyncExecution::ThreadPool, [WeakThis, PrepareGeneration, Launch, ModelPath, FallbackLevel]()
    {
        TSharedPtr<FPrepared> Prepared = PrepareLaunch(Launch, ModelPath, FallbackLevel);
        AsyncTask(ENamedThreads::GameThread, [WeakThis, PrepareGeneration, Prepared]()
        {
            if (const TSharedPtr<FLocalLlamaServer> Self = WeakThis.Pin())
            {
                Self->OnPrepared(PrepareGeneration, Prepared);
            }
        });
    });
}

void FLocalLlamaServer::OnPrepared(uint64 PrepareGeneration, TSharedPtr<FPrepared> Prepared)
{
    if (PrepareGeneration != Generation || bShuttingDown || Status.State != EUEAssistServerState::Preparing)
    {
        return;
    }
    if (!Prepared.IsValid() || !Prepared->bOk)
    {
        Status.State = EUEAssistServerState::Failed;
        Status.LastError = Prepared.IsValid() ? Prepared->Error : TEXT("Préparation de llama-server impossible.");
        FUEAssistRunLogger::Append(TEXT("llama-server: ") + Status.LastError);
        CompletePending(false, Status.LastError);
        return;
    }

    // A model that only fits by reading from the disk (or that will be very slow) is never refused: the user sees the
    // estimate and decides. Asked once per model and session, never in unattended runs or automation tests.
    const FUEAssistTuning& Planned = Prepared->Tuning;
    if (!Prepared->bAdopt && Planned.bSlow && Prepared->FallbackLevel == 0 && GetDefault<UUEAssistSettings>()->bConfirmSlowModelLoad
        && !FApp::IsUnattended() && !GIsAutomationTesting && !AcceptedSlowModels.Contains(Status.ModelPath))
    {
        const FString Message = FString::Printf(TEXT("%s ne tient pas entièrement en mémoire rapide sur ce PC.\n\nRépartition estimée : %.1f Go sur le GPU, %.1f Go en RAM, %.1f Go relus depuis le disque.\n%s.\n\nLe modèle fonctionnera, mais lentement. Le charger quand même ?\n(Non : choisis un modèle plus petit, une quantification plus légère ou le moteur en ligne.)"),
            *FPaths::GetCleanFilename(Status.ModelPath), Planned.GpuMiB / 1024.0, Planned.RamMiB / 1024.0, Planned.DiskMiB / 1024.0,
            Planned.SpeedSummary.IsEmpty() ? TEXT("Vitesse inconnue") : *(Planned.SpeedSummary.Left(1).ToUpper() + Planned.SpeedSummary.RightChop(1)));
        if (!UEAssist::Confirm(NSLOCTEXT("UEAssistServer", "SlowTitle", "Modèle lent sur ce PC"), FText::FromString(Message)))
        {
            Status.State = EUEAssistServerState::Failed;
            Status.LastError = TEXT("Chargement annulé : modèle trop lent pour ce PC selon l'estimation. Choisis un modèle plus petit, une quantification plus légère ou le moteur en ligne (ou relance pour l'accepter).");
            FUEAssistRunLogger::Append(TEXT("llama-server: ") + Status.LastError);
            Signature.Reset();
            CompletePending(false, Status.LastError);
            return;
        }
        AcceptedSlowModels.Add(Status.ModelPath);
    }

    ExePath = Prepared->ExePath;
    Status.Build = Prepared->Build;
    Status.Port = Prepared->Port;
    Status.Model = Prepared->Model;
    Status.Tuning = Prepared->Tuning;
    Status.bHasGpu = Prepared->bHasGpu;
    Status.bGlobalVram = Prepared->bGlobalVram;
    Status.Gpu = Prepared->Gpu;
    Status.FallbackLevel = Prepared->FallbackLevel;
    Status.ProjectorPath = Prepared->ProjectorPath;
    Status.ApiKey = Prepared->ApiKey;
    Status.bVision = !Prepared->ProjectorPath.IsEmpty();
    // Until here DraftPath is the draft of the previous launch of this model: a measured speed only holds for the same draft.
    if (Prepared->DraftPath != Status.DraftPath)
    {
        Status.LastTokensPerSecond = 0.0;
    }
    Status.DraftPath = Prepared->DraftPath;
    Status.DraftMax = Prepared->DraftMax;
    Status.DraftSpeedup = Prepared->DraftSpeedup;

    if (Prepared->bAdopt)
    {
        Process = FPlatformProcess::OpenProcess(Prepared->AdoptPid);
        ProcessId = Prepared->AdoptPid;
        Status.ActualGpuLayers = Prepared->AdoptGpuLayers;
        Status.ActualTotalLayers = Prepared->AdoptTotalLayers;
        FUEAssistRunLogger::Append(FString::Printf(TEXT("llama-server: reprise du serveur déjà lancé (pid %u, port %d)."), ProcessId, Status.Port));
    }
    else
    {
        IFileManager::Get().MakeDirectory(*FUEAssistRunLogger::GetLogDir(), true);
        IFileManager::Get().Delete(*GetServerLogPath(), false, true, true);
        Process = FPlatformProcess::CreateProc(*Prepared->ExePath, *Prepared->Arguments, true, true, true, &ProcessId, 0, *FPaths::GetPath(Prepared->ExePath), nullptr, nullptr);
        FUEAssistRunLogger::Append(FString::Printf(TEXT("llama-server: lancement de %s (niveau de repli %d) %s | %s"),
            *Prepared->ExePath, Prepared->FallbackLevel, *(Prepared->ApiKey.IsEmpty() ? Prepared->Arguments : Prepared->Arguments.Replace(*Prepared->ApiKey, TEXT("***"))), *FString::Join(Prepared->Tuning.Reasons, TEXT(" "))));
        if (!Process.IsValid())
        {
            Status.State = EUEAssistServerState::Failed;
            Status.LastError = TEXT("Impossible de lancer llama-server.");
            CompletePending(false, Status.LastError);
            return;
        }
    }

    Status.State = EUEAssistServerState::Loading;
    LaunchStartTime = FPlatformTime::Seconds();
    TWeakPtr<FLocalLlamaServer> WeakThis = AsShared();
    HealthTicker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakThis](float DeltaTime)
    {
        const TSharedPtr<FLocalLlamaServer> Self = WeakThis.Pin();
        return Self.IsValid() && Self->TickHealth(DeltaTime);
    }), 0.5f);
}

bool FLocalLlamaServer::TickHealth(float)
{
    if (Status.State != EUEAssistServerState::Loading)
    {
        HealthTicker.Reset();
        return false;
    }

    if (!IsProcessAlive())
    {
        HealthTicker.Reset();
        const FString Tail = LogTail(1500);
        const FString Explanation = UEAssist::Tuning::DescribeLoadFailure(LogTail(20000));
        OnLaunchFailed(FString::Printf(TEXT("%sllama-server s'est arrêté pendant le chargement. Fin du journal :\n%s"),
            Explanation.IsEmpty() ? TEXT("") : *(Explanation + TEXT("\n\n")), *Tail), UEAssist::Tuning::LooksLikeOutOfMemory(Tail));
        return false;
    }

    const float Timeout = GetDefault<UUEAssistSettings>()->ModelLoadTimeoutSeconds;
    if (FPlatformTime::Seconds() - LaunchStartTime > Timeout)
    {
        HealthTicker.Reset();
        OnLaunchFailed(FString::Printf(TEXT("Chargement du modèle trop long (plus de %.0f s)."), Timeout), false);
        return false;
    }

    if (HealthRequest.IsValid())
    {
        return true;
    }

    const uint64 CheckGeneration = Generation;
    TWeakPtr<FLocalLlamaServer> WeakThis = AsShared();
    HealthRequest = FHttpModule::Get().CreateRequest();
    HealthRequest->SetURL(GetBaseUrl() + TEXT("/health"));
    if (!Status.ApiKey.IsEmpty())
    {
        HealthRequest->SetHeader(TEXT("Authorization"), TEXT("Bearer ") + Status.ApiKey);
    }
    HealthRequest->SetVerb(TEXT("GET"));
    HealthRequest->SetTimeout(2.0f);
    HealthRequest->OnProcessRequestComplete().BindLambda([WeakThis, CheckGeneration](FHttpRequestPtr, FHttpResponsePtr Response, bool bConnected)
    {
        const TSharedPtr<FLocalLlamaServer> Self = WeakThis.Pin();
        if (!Self.IsValid())
        {
            return;
        }
        Self->HealthRequest.Reset();
        if (CheckGeneration == Self->Generation && Self->Status.State == EUEAssistServerState::Loading
            && bConnected && Response.IsValid() && Response->GetResponseCode() == 200)
        {
            Self->OnHealthy();
        }
    });
    if (!HealthRequest->ProcessRequest())
    {
        HealthRequest.Reset();
    }
    return true;
}

void FLocalLlamaServer::OnHealthy()
{
    // The draft made --fit take VRAM back from the model (layers moved off the GPU): reload without it, never slower.
    if (!Status.DraftPath.IsEmpty() && !bSkipDraft && UEAssist::Speculative::LogShowsFitShortfall(ReadSharedFile(GetServerLogPath())))
    {
        OnLaunchFailed(TEXT("Le modèle brouillon laissait trop peu de VRAM au modèle principal."), true);
        return;
    }
    StopHealthChecks();
    Status.State = EUEAssistServerState::Ready;
    Status.LastLoadSeconds = FPlatformTime::Seconds() - LaunchStartTime;

    int32 Offloaded = 0;
    int32 Total = 0;
    if (UEAssist::Tuning::ParseOffloadedLayers(ReadSharedFile(GetServerLogPath()), Offloaded, Total, Status.DraftPath.IsEmpty() ? 0 : Status.Tuning.TotalLayers))
    {
        Status.ActualGpuLayers = Offloaded;
        Status.ActualTotalLayers = Total;
    }

    WriteStateFile();
    // Recent llama.cpp builds no longer log the offloaded layer count: the VRAM taken is measured just after.
    const FString Layers = Status.ActualGpuLayers >= 0 ? FString::Printf(TEXT("couches GPU %d/%d"), Status.ActualGpuLayers, Status.ActualTotalLayers) : FString(TEXT("couches GPU réparties par llama.cpp"));
    const FString Extras = FString(Status.bVision ? TEXT(", vision") : TEXT(""))
        + (Status.DraftPath.IsEmpty() ? FString() : FString::Printf(TEXT(", brouillon %s, %d tokens par étape"), *FPaths::GetCleanFilename(Status.DraftPath), Status.DraftMax));
    FUEAssistRunLogger::Append(FString::Printf(TEXT("llama-server prêt en %.1f s (port %d, %s, contexte %d, cache KV %s%s)."),
        Status.LastLoadSeconds, Status.Port, *Layers, Status.Tuning.ContextSize, *Status.Tuning.KvCacheType, *Extras));
    MeasureModelVram();
    CompletePending(true, FString());
}

void FLocalLlamaServer::MeasureModelVram()
{
    // Recent llama.cpp builds no longer log the offloaded layer count at the default verbosity, and their
    // own free-memory view ignores other processes on Windows: measure the whole GPU before and after loading.
    if (!Status.bHasGpu || !Status.bGlobalVram)
    {
        return;
    }
    const uint64 MeasureGeneration = Generation;
    const FString Description = Status.Gpu.Description;
    TWeakPtr<FLocalLlamaServer> WeakThis = AsShared();
    VramTask = Async(EAsyncExecution::ThreadPool, [WeakThis, MeasureGeneration, Description]()
    {
        const int64 FreeAfter = QueryGlobalFreeMiB(Description);
        AsyncTask(ENamedThreads::GameThread, [WeakThis, MeasureGeneration, FreeAfter]()
        {
            const TSharedPtr<FLocalLlamaServer> Self = WeakThis.Pin();
            if (Self.IsValid() && FreeAfter >= 0 && MeasureGeneration == Self->Generation && Self->Status.State == EUEAssistServerState::Ready)
            {
                Self->Status.ModelVramMiB = FMath::Max<int64>(0, Self->Status.Gpu.FreeMiB - FreeAfter);
                FUEAssistRunLogger::Append(FString::Printf(TEXT("llama-server: VRAM utilisée par le modèle %lld Mio, VRAM encore libre %lld Mio."), Self->Status.ModelVramMiB, FreeAfter));
            }
        });
    });
}

void FLocalLlamaServer::OnLaunchFailed(const FString& Error, bool bMayBeOutOfMemory)
{
    StopHealthChecks();
    KillProcess();
    IFileManager::Get().Delete(*GetStateFilePath(), false, true, true);

    const UUEAssistSettings* Settings = GetDefault<UUEAssistSettings>();
    // A projector that does not fit the model (or this llama.cpp) stops the load: run the model without vision.
    if (!bMayBeOutOfMemory && !bShuttingDown && Status.bVision && !bSkipProjector)
    {
        bSkipProjector = true;
        FUEAssistRunLogger::Append(FString::Printf(TEXT("llama-server: échec au chargement avec le projecteur vision %s, nouvel essai sans la vision. %s"), *Status.ProjectorPath, *Error.Left(600)));
        BeginPrepare(Status.ModelPath, Status.FallbackLevel);
        return;
    }
    // A draft model that stops the load (refused by llama.cpp, out of memory, too slow to load) or squeezes the model: the
    // model runs without it, at the same level, before any lighter setting. A refusal written in the log is remembered on
    // this PC for this pair of files; memory or time problems only skip the draft for this load.
    if (!bShuttingDown && !Status.DraftPath.IsEmpty() && !bSkipDraft)
    {
        bSkipDraft = true;
        const bool bRefused = !bMayBeOutOfMemory && UEAssist::Speculative::LogBlamesDraft(LogTail(20000));
        if (bRefused)
        {
            UEAssist::Speculative::MarkFailed(Status.ModelPath, Status.DraftPath);
        }
        FUEAssistRunLogger::Append(FString::Printf(TEXT("llama-server: échec au chargement avec le modèle brouillon %s%s, nouvel essai sans décodage spéculatif. %s"),
            *Status.DraftPath, bRefused ? TEXT(" (refusé par llama.cpp, ne sera plus essayé)") : TEXT(""), *Error.Left(600)));
        BeginPrepare(Status.ModelPath, Status.FallbackLevel);
        return;
    }
    if (bMayBeOutOfMemory && !bShuttingDown && Settings->GpuLayersOverride < 0 && Status.FallbackLevel < UEAssist::Tuning::MaxFallbackLevel)
    {
        const int32 NextLevel = Status.FallbackLevel + 1;
        FUEAssistRunLogger::Append(FString::Printf(TEXT("llama-server: mémoire insuffisante au chargement, nouvel essai avec des réglages plus légers (niveau %d)."), NextLevel));
        BeginPrepare(Status.ModelPath, NextLevel);
        return;
    }
    // A bundled build that dies at load for another reason (GPU unsupported by this CUDA build...): the next build is tried.
    const int32 Bundled = UEAssist::LlamaBuilds::GetCandidates(GetDefault<UUEAssistSettings>()->LlamaServerPath.FilePath).Num();
    if (!bMayBeOutOfMemory && !bShuttingDown && Status.FallbackLevel == 0 && Status.Build != UEAssist::LlamaBuilds::Label(EUEAssistLlamaBuild::Custom)
        && SkippedBuilds + 1 < Bundled)
    {
        ++SkippedBuilds;
        FUEAssistRunLogger::Append(FString::Printf(TEXT("llama-server: le build %s s'est arrêté au chargement, essai du build suivant. %s"), *Status.Build, *Error.Left(600)));
        BeginPrepare(Status.ModelPath, 0);
        return;
    }

    Status.State = EUEAssistServerState::Failed;
    Status.LastError = Error;
    FUEAssistRunLogger::Append(TEXT("llama-server: ") + Error);
    CompletePending(false, Error);
}

void FLocalLlamaServer::CompletePending(bool bReady, const FString& Error)
{
    TArray<FReadyCallback> Callbacks = MoveTemp(Pending);
    Pending.Reset();
    for (FReadyCallback& Callback : Callbacks)
    {
        if (Callback)
        {
            Callback(bReady, Error);
        }
    }
}

void FLocalLlamaServer::StopHealthChecks()
{
    if (HealthTicker.IsValid())
    {
        FTSTicker::RemoveTicker(HealthTicker);
        HealthTicker.Reset();
    }
    if (HealthRequest.IsValid())
    {
        HealthRequest->OnProcessRequestComplete().Unbind();
        HealthRequest->CancelRequest();
        HealthRequest.Reset();
    }
}

void FLocalLlamaServer::KillProcess()
{
    if (Process.IsValid())
    {
        if (FPlatformProcess::IsProcRunning(Process))
        {
            FPlatformProcess::TerminateProc(Process, true);
            // Termination is asynchronous: a relaunch right after would measure the VRAM the dying process still holds.
            for (int32 Wait = 0; Wait < 30 && FPlatformProcess::IsProcRunning(Process); ++Wait)
            {
                FPlatformProcess::Sleep(0.1f);
            }
        }
        FPlatformProcess::CloseProc(Process);
    }
    Process = FProcHandle();
    ProcessId = 0;
}

void FLocalLlamaServer::Stop(const FString& Reason)
{
    ++Generation;
    StopHealthChecks();
    const bool bWasActive = IsActive();
    KillProcess();
    IFileManager::Get().Delete(*GetStateFilePath(), false, true, true);

    Status.State = EUEAssistServerState::Stopped;
    Status.ActualGpuLayers = -1;
    Status.ModelVramMiB = -1;
    Signature.Reset();
    if (bWasActive)
    {
        FUEAssistRunLogger::Append(TEXT("llama-server arrêté : ") + Reason);
    }
    CompletePending(false, Reason.IsEmpty() ? TEXT("llama-server arrêté.") : Reason);
}

void FLocalLlamaServer::Shutdown()
{
    bShuttingDown = true;
    ++Generation;
    if (PrepareTask.IsValid())
    {
        PrepareTask.WaitFor(FTimespan::FromSeconds(15.0));
    }
    if (VramTask.IsValid())
    {
        VramTask.WaitFor(FTimespan::FromSeconds(10.0));
    }

    if (GetDefault<UUEAssistSettings>()->bKeepServerRunningAfterExit && Status.State == EUEAssistServerState::Ready && IsProcessAlive())
    {
        // Leave the process (and its state file) for the next editor session.
        StopHealthChecks();
        if (Process.IsValid())
        {
            FPlatformProcess::CloseProc(Process);
            Process = FProcHandle();
        }
        CompletePending(false, TEXT("Arrêt de l'éditeur."));
        return;
    }
    Stop(TEXT("Arrêt de l'éditeur."));
}

void FLocalLlamaServer::WriteStateFile() const
{
    TSharedRef<FJsonObject> State = MakeShared<FJsonObject>();
    State->SetNumberField(TEXT("pid"), ProcessId);
    State->SetNumberField(TEXT("port"), Status.Port);
    State->SetStringField(TEXT("signature"), Signature);
    State->SetStringField(TEXT("model"), Status.ModelPath);
    State->SetStringField(TEXT("build"), Status.Build);
    State->SetNumberField(TEXT("gpu_layers"), Status.ActualGpuLayers);
    State->SetNumberField(TEXT("total_layers"), Status.ActualTotalLayers);
    State->SetNumberField(TEXT("context"), Status.Tuning.ContextSize);
    State->SetStringField(TEXT("kv_cache"), Status.Tuning.KvCacheType);
    State->SetStringField(TEXT("projector"), Status.ProjectorPath);
    State->SetStringField(TEXT("api_key"), Status.ApiKey);
    State->SetStringField(TEXT("draft"), Status.DraftPath);
    State->SetNumberField(TEXT("draft_max"), Status.DraftMax);
    FFileHelper::SaveStringToFile(UEAssist::Json::Serialize(State), *GetStateFilePath(), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
}

FString FLocalLlamaServer::DescribeStatus() const
{
    switch (Status.State)
    {
    case EUEAssistServerState::Preparing:
        return TEXT("Local : analyse du matériel et du modèle...");
    case EUEAssistServerState::Loading:
        return FString::Printf(TEXT("Local : chargement du modèle (%.0f s)..."), FPlatformTime::Seconds() - LaunchStartTime);
    case EUEAssistServerState::Ready:
    {
        FString Layers;
        if (Status.ActualGpuLayers >= 0)
        {
            Layers = FString::Printf(TEXT("GPU %d/%d couches"), Status.ActualGpuLayers, Status.ActualTotalLayers);
        }
        else if (Status.Tuning.GpuLayers >= 0)
        {
            Layers = FString::Printf(TEXT("GPU %d/%d couches"), FMath::Min(Status.Tuning.GpuLayers, Status.Tuning.TotalLayers), Status.Tuning.TotalLayers);
        }
        else if (Status.Tuning.EstimatedGpuLayers >= 0)
        {
            Layers = FString::Printf(TEXT("GPU ~%d/%d couches"), Status.Tuning.EstimatedGpuLayers, Status.Tuning.TotalLayers);
        }
        else
        {
            Layers = TEXT("GPU auto");
        }
        if (Status.ModelVramMiB >= 0)
        {
            Layers += FString::Printf(TEXT(" (VRAM modèle %.1f Go)"), Status.ModelVramMiB / 1024.0);
        }
        FString Text = FString::Printf(TEXT("Local : %s | %s | ctx %d | KV %s"),
            *FPaths::GetBaseFilename(Status.ModelPath), *Layers, Status.Tuning.ContextSize, *Status.Tuning.KvCacheType);
        if (Status.bHasGpu)
        {
            Text += FString::Printf(TEXT(" | %s"), *Status.Gpu.Description);
        }
        if (!Status.Build.IsEmpty())
        {
            Text += FString::Printf(TEXT(" | llama.cpp %s"), *Status.Build);
        }
        if (Status.bVision)
        {
            Text += TEXT(" | vision");
        }
        if (!Status.DraftPath.IsEmpty())
        {
            if (Status.DraftedTokens > 0)
            {
                Text += FString::Printf(TEXT(" | spéculatif, %.0f %% acceptés"), 100.0 * static_cast<double>(Status.AcceptedDraftTokens) / static_cast<double>(Status.DraftedTokens));
            }
            else
            {
                Text += Status.DraftSpeedup > 1.0 ? FString::Printf(TEXT(" | spéculatif x%.1f attendu"), Status.DraftSpeedup) : FString(TEXT(" | spéculatif"));
            }
        }
        if (Status.LastTokensPerSecond > 0.0)
        {
            Text += FString::Printf(TEXT(" | %.1f tok/s"), Status.LastTokensPerSecond);
        }
        if (Status.FallbackLevel > 0)
        {
            Text += FString::Printf(TEXT(" | profil allégé (niveau %d)"), Status.FallbackLevel);
        }
        return Text;
    }
    case EUEAssistServerState::Failed:
        return TEXT("Local : échec du chargement (voir la sortie)");
    default:
        return TEXT("Local : modèle non chargé");
    }
}
