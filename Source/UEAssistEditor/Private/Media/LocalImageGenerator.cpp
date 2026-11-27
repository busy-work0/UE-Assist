#include "Media/LocalImageGenerator.h"

#include "AI/LocalLlamaServer.h"
#include "AI/UEAssistLlamaBuilds.h"
#include "Async/Async.h"
#include "Core/UEAssistProcess.h"
#include "Core/UEAssistTuning.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Interfaces/IPluginManager.h"
#include "Internationalization/Regex.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Runtime/UEAssistResourceGovernor.h"
#include "Runtime/UEAssistRunLogger.h"
#include "UEAssistSettings.h"

namespace
{
    FString ExistingFile(const FString& Path)
    {
        const FString Trimmed = Path.TrimStartAndEnd();
        return !Trimmed.IsEmpty() && FPaths::FileExists(Trimmed) ? FPaths::ConvertRelativePathToFull(Trimmed) : FString();
    }

    FString SdCliLogPath()
    {
        return FPaths::ConvertRelativePathToFull(FPaths::Combine(FUEAssistRunLogger::GetLogDir(), TEXT("sd-cli.log")));
    }
}

void FLocalImageGenerator::Initialize(TSharedPtr<FLocalLlamaServer> InServer, TSharedPtr<FUEAssistResourceGovernor> InGovernor)
{
    Server = InServer;
    Governor = InGovernor;
}

void FLocalImageGenerator::Shutdown()
{
    if (bBusy)
    {
        Cancel();
    }
    OnStatus = nullptr;
    OnDone = nullptr;
}

FString FLocalImageGenerator::GetBundledRoot()
{
    const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("UEAssist"));
    return Plugin.IsValid() ? FPaths::ConvertRelativePathToFull(FPaths::Combine(Plugin->GetBaseDir(), TEXT("ThirdParty"), TEXT("stable-diffusion.cpp"))) : FString();
}

FString FLocalImageGenerator::FindExecutable(const FString& CustomExe)
{
    const FString Custom = ExistingFile(CustomExe);
    if (!Custom.IsEmpty())
    {
        return Custom;
    }
    const FString Root = GetBundledRoot();
    for (const TCHAR* Build : { TEXT("win64-cuda"), TEXT("win64-vulkan") })
    {
        const FString Exe = FPaths::Combine(Root, Build, TEXT("sd-cli.exe"));
        if (!Root.IsEmpty() && FPaths::FileExists(Exe))
        {
            return Exe;
        }
    }
    return FString();
}

FUEAssistImageSettings FLocalImageGenerator::ReadSettings()
{
    const UUEAssistSettings* Settings = GetDefault<UUEAssistSettings>();
    FUEAssistImageSettings Out;
    Out.Exe = FindExecutable(Settings->LocalImageExePath.FilePath);
    Out.Model = ExistingFile(Settings->ImageModelPath.FilePath);
    Out.DiffusionModel = ExistingFile(Settings->ImageDiffusionModelPath.FilePath);
    Out.Vae = ExistingFile(Settings->ImageVaePath.FilePath);
    Out.ClipL = ExistingFile(Settings->ImageClipLPath.FilePath);
    Out.T5 = ExistingFile(Settings->ImageT5Path.FilePath);
    Out.Llm = ExistingFile(Settings->ImageLlmPath.FilePath);
    Out.Width = Settings->ImageWidth;
    Out.Height = Settings->ImageHeight;
    Out.Steps = Settings->ImageSteps;
    Out.CfgScale = Settings->ImageCfgScale;
    Out.Sampler = Settings->ImageSamplingMethod.TrimStartAndEnd();
    Out.NegativePrompt = Settings->ImageNegativePrompt.TrimStartAndEnd();
    Out.bOffloadToCpu = Settings->bImageOffloadToCpu;
    Out.TimeoutSeconds = Settings->ImageTimeoutSeconds;
    return Out;
}

bool FLocalImageGenerator::CheckSetup(FString& OutReason)
{
    const UUEAssistSettings* Settings = GetDefault<UUEAssistSettings>();
    if (FindExecutable(Settings->LocalImageExePath.FilePath).IsEmpty())
    {
        OutReason = TEXT("Génération d'images locale non installée : lance Tools/Get-StableDiffusionCpp.ps1 (ou Assistant > Installer la génération d'images), puis choisis un modèle image dans Réglages > Média > Image locale. Sinon, choisis le moteur « En ligne ».");
        return false;
    }
    if (ExistingFile(Settings->ImageModelPath.FilePath).IsEmpty() && ExistingFile(Settings->ImageDiffusionModelPath.FilePath).IsEmpty())
    {
        OutReason = TEXT("Aucun modèle image local : choisis un fichier (SD 1.5, SDXL, SD-Turbo... en .safetensors ou .gguf) dans Réglages > Média > Image locale, ou le moteur « En ligne ».");
        return false;
    }
    OutReason.Reset();
    return true;
}

FString FLocalImageGenerator::BuildArguments(const FUEAssistImageSettings& S, const FString& Prompt, int32 Seed, const FString& Output, const FString& Backend)
{
    using UEAssist::Process::QuoteArgument;
    FString Args = TEXT("-M img_gen");
    if (!S.DiffusionModel.IsEmpty())
    {
        Args += TEXT(" --diffusion-model ") + QuoteArgument(S.DiffusionModel);
    }
    else
    {
        Args += TEXT(" -m ") + QuoteArgument(S.Model);
    }
    auto Optional = [&Args](const TCHAR* Option, const FString& Path)
    {
        if (!Path.IsEmpty())
        {
            Args += FString::Printf(TEXT(" %s %s"), Option, *QuoteArgument(Path));
        }
    };
    Optional(TEXT("--vae"), S.Vae);
    Optional(TEXT("--clip_l"), S.ClipL);
    Optional(TEXT("--t5xxl"), S.T5);
    Optional(TEXT("--llm"), S.Llm);
    Args += TEXT(" -p ") + QuoteArgument(Prompt);
    if (!S.NegativePrompt.IsEmpty())
    {
        Args += TEXT(" -n ") + QuoteArgument(S.NegativePrompt);
    }
    // Dimensions must be multiples of 64 for the latent space.
    const int32 Width = FMath::Max(64, (S.Width / 64) * 64);
    const int32 Height = FMath::Max(64, (S.Height / 64) * 64);
    Args += FString::Printf(TEXT(" -W %d -H %d --steps %d --cfg-scale %.2f -s %d"), Width, Height, FMath::Max(1, S.Steps), S.CfgScale, Seed);
    if (!S.Sampler.IsEmpty())
    {
        Args += TEXT(" --sampling-method ") + QuoteArgument(S.Sampler);
    }
    if (S.bOffloadToCpu || S.MemoryLevel >= 1)
    {
        Args += TEXT(" --offload-to-cpu");
    }
    FString Assignment = Backend;
    if (S.MemoryLevel == 2)
    {
        // Text encoders and VAE on the CPU, diffusion on the GPU.
        Assignment = Backend.IsEmpty() ? FString(TEXT("clip=cpu,vae=cpu")) : FString::Printf(TEXT("clip=cpu,vae=cpu,diffusion=%s"), *Backend);
    }
    else if (S.MemoryLevel >= 3)
    {
        Assignment = TEXT("cpu");
    }
    if (!Assignment.IsEmpty())
    {
        Args += TEXT(" --backend ") + QuoteArgument(Assignment);
    }
    Args += TEXT(" -o ") + QuoteArgument(Output);
    return Args;
}

FString FLocalImageGenerator::PickBackend(const FString& ListDevicesOutput)
{
    TArray<FString> Lines;
    ListDevicesOutput.ParseIntoArrayLines(Lines);
    TArray<FUEAssistDeviceInfo> Gpus;
    for (const FString& Line : Lines)
    {
        FString Name;
        FString Description;
        if (!Line.Split(TEXT("\t"), &Name, &Description))
        {
            continue;
        }
        Name.TrimStartAndEndInline();
        // Device lines only ("Vulkan1<TAB>NVIDIA ..."), not log lines that happen to contain a tab.
        if (Name.IsEmpty() || Name.Contains(TEXT(" ")) || Name.Equals(TEXT("CPU"), ESearchCase::IgnoreCase))
        {
            continue;
        }
        FUEAssistDeviceInfo Device;
        Device.Name = Name;
        Device.Description = Description.TrimStartAndEnd();
        Gpus.Add(Device);
    }
    if (Gpus.Num() < 2)
    {
        return FString();
    }
    for (const FUEAssistDeviceInfo& Gpu : Gpus)
    {
        if (!UEAssist::LlamaBuilds::LooksIntegratedGpu(Gpu.Description))
        {
            return Gpu.Name.ToLower();
        }
    }
    return FString();
}

bool FLocalImageGenerator::ParseProgress(const FString& Text, int32& OutStep, int32& OutTotal)
{
    const FRegexPattern Pattern(TEXT("\\|\\s*(\\d+)/(\\d+)\\s*-"));
    FRegexMatcher Matcher(Pattern, Text);
    bool bFound = false;
    while (Matcher.FindNext())
    {
        OutStep = FCString::Atoi(*Matcher.GetCaptureGroup(1));
        OutTotal = FCString::Atoi(*Matcher.GetCaptureGroup(2));
        bFound = true;
    }
    return bFound;
}

void FLocalImageGenerator::SetStatus(const FString& Text)
{
    if (Text != LastStatus)
    {
        LastStatus = Text;
        if (OnStatus)
        {
            OnStatus(Text);
        }
    }
}

void FLocalImageGenerator::GenerateAsync(const FString& Prompt, int32 Seed, FUEAssistStatusCallback InOnStatus, FUEAssistMediaCallback InOnDone)
{
    check(IsInGameThread());
    auto Fail = [&InOnDone](const FString& Error)
    {
        FUEAssistMediaResult Result;
        Result.Error = Error;
        if (InOnDone) { InOnDone(Result); }
    };
    if (bBusy)
    {
        Fail(TEXT("Une image locale est déjà en cours de génération."));
        return;
    }
    FString Reason;
    if (!IsConfigured(Reason))
    {
        Fail(Reason);
        return;
    }
    if (Governor.IsValid())
    {
        if (Governor->IsPlayInEditorActive())
        {
            Fail(TEXT("Play In Editor en cours : la génération d'images locale attend la fin de la session."));
            return;
        }
        if (!Governor->TryAcquire(EUEAssistGpuClient::LocalImage, Reason))
        {
            Fail(Reason);
            return;
        }
    }

    bBusy = true;
    ++JobGeneration;
    Job = ReadSettings();
    JobPrompt = Prompt;
    JobSeed = Seed;
    OnStatus = MoveTemp(InOnStatus);
    OnDone = MoveTemp(InOnDone);
    LastStatus.Reset();
    Output.Reset();
    StartTime = FPlatformTime::Seconds();

    const FString MediaDir = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("UE_ASSIST"), TEXT("media")));
    IFileManager::Get().MakeDirectory(*MediaDir, true);
    OutputPath = FPaths::Combine(MediaDir, FString::Printf(TEXT("local_%s_%d.png"), *FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S")), Seed));
    // Start from the memory level that worked last time for this model and size.
    Job.MemoryLevel = WorkingMemoryLevel.FindRef(MeasureKey());
    if (const double* Previous = MeasuredSeconds.Find(MeasureKey()))
    {
        SetStatus(FString::Printf(TEXT("Image locale : environ %s d'après la génération précédente..."), *UEAssist::Tuning::FormatDuration(*Previous)));
    }

    if (GetDefault<UUEAssistSettings>()->bFreeVramForImages && Server.IsValid() && Server->IsActive())
    {
        Server->Stop(TEXT("Génération d'image locale : modèle de texte déchargé pour libérer la VRAM (rechargé à la prochaine demande)."));
    }

    if (const FString* Cached = BackendCache.Find(Job.Exe))
    {
        Launch(*Cached);
        return;
    }
    SetStatus(TEXT("Image locale : détection du GPU..."));
    const FString Exe = Job.Exe;
    const uint64 Generation = JobGeneration;
    TWeakPtr<FLocalImageGenerator> WeakThis = AsShared();
    Async(EAsyncExecution::ThreadPool, [WeakThis, Exe, Generation]()
    {
        int32 Code = 0;
        FString Devices;
        UEAssist::Process::ExecWithTimeout(Exe, TEXT("--list-devices"), FPaths::GetPath(Exe), 60.0, Code, Devices);
        const FString Backend = PickBackend(Devices);
        AsyncTask(ENamedThreads::GameThread, [WeakThis, Exe, Generation, Backend]()
        {
            const TSharedPtr<FLocalImageGenerator> Self = WeakThis.Pin();
            if (Self.IsValid() && Self->bBusy && Self->JobGeneration == Generation)
            {
                Self->BackendCache.Add(Exe, Backend);
                Self->Launch(Backend);
            }
        });
    });
}

FString FLocalImageGenerator::MeasureKey() const
{
    return FString::Printf(TEXT("%s|%s|%dx%d|%d"), *Job.Model, *Job.DiffusionModel, Job.Width, Job.Height, Job.Steps);
}

void FLocalImageGenerator::ClosePipesAndProcess()
{
    if (Process.IsValid())
    {
        FPlatformProcess::CloseProc(Process);
        Process = FProcHandle();
    }
    if (ReadPipe || WritePipe)
    {
        FPlatformProcess::ClosePipe(ReadPipe, WritePipe);
        ReadPipe = nullptr;
        WritePipe = nullptr;
    }
}

void FLocalImageGenerator::Launch(const FString& Backend)
{
    JobBackend = Backend;
    const FString Args = BuildArguments(Job, JobPrompt, JobSeed, OutputPath, Backend);
    FUEAssistRunLogger::Append(FString::Printf(TEXT("sd-cli: %s %s"), *Job.Exe, *Args));
    if (!FPlatformProcess::CreatePipe(ReadPipe, WritePipe))
    {
        FUEAssistMediaResult Result;
        Result.Error = TEXT("Impossible de créer le canal de sortie de sd-cli.");
        Finish(MoveTemp(Result));
        return;
    }
    Process = FPlatformProcess::CreateProc(*Job.Exe, *Args, false, true, true, nullptr, 0, *FPaths::GetPath(Job.Exe), WritePipe, nullptr);
    if (!Process.IsValid())
    {
        FUEAssistMediaResult Result;
        Result.Error = FString::Printf(TEXT("Impossible de lancer %s."), *Job.Exe);
        Finish(MoveTemp(Result));
        return;
    }
    SetStatus(TEXT("Image locale : chargement du modèle..."));
    TWeakPtr<FLocalImageGenerator> WeakThis = AsShared();
    Ticker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakThis](float DeltaTime)
    {
        const TSharedPtr<FLocalImageGenerator> Self = WeakThis.Pin();
        return Self.IsValid() && Self->Tick(DeltaTime);
    }), 0.25f);
}

bool FLocalImageGenerator::Tick(float)
{
    if (!bBusy)
    {
        Ticker.Reset();
        return false;
    }
    Output += FPlatformProcess::ReadPipe(ReadPipe);
    int32 Step = 0;
    int32 Total = 0;
    if (ParseProgress(Output.Right(4000), Step, Total) && Total > 0)
    {
        SetStatus(FString::Printf(TEXT("Image locale : étape %d/%d (%.0f s)"), Step, Total, FPlatformTime::Seconds() - StartTime));
    }

    if (FPlatformProcess::IsProcRunning(Process))
    {
        if (FPlatformTime::Seconds() - StartTime > Job.TimeoutSeconds)
        {
            FPlatformProcess::TerminateProc(Process, true);
            FUEAssistMediaResult Result;
            Result.Error = FString::Printf(TEXT("Génération d'image trop longue (plus de %.0f s) : arrêtée. Réduis la taille ou le nombre d'étapes."), Job.TimeoutSeconds);
            Ticker.Reset();
            Finish(MoveTemp(Result));
            return false;
        }
        return true;
    }

    Output += FPlatformProcess::ReadPipe(ReadPipe);
    int32 ReturnCode = -1;
    FPlatformProcess::GetProcReturnCode(Process, &ReturnCode);
    FUEAssistMediaResult Result;
    Result.Kind = UEAssist::MediaKind::Image;
    Result.Source = TEXT("stable-diffusion.cpp (local)");
    Result.Model = FPaths::GetBaseFilename(Job.DiffusionModel.IsEmpty() ? Job.Model : Job.DiffusionModel);
    Result.License = TEXT("Licence du modèle image utilisé (à vérifier selon le fichier).");
    if (ReturnCode == 0 && FPaths::FileExists(OutputPath))
    {
        Result.bSuccess = true;
        Result.Files.Add(OutputPath);
        const double Seconds = FPlatformTime::Seconds() - StartTime;
        MeasuredSeconds.Add(MeasureKey(), Seconds);
        WorkingMemoryLevel.Add(MeasureKey(), Job.MemoryLevel);
        FUEAssistRunLogger::Append(FString::Printf(TEXT("sd-cli: image écrite en %.1f s (niveau mémoire %d) : %s"), Seconds, Job.MemoryLevel, *OutputPath));
    }
    else
    {
        const FString Lower = Output.ToLower();
        const bool bOutOfMemory = Lower.Contains(TEXT("out of memory")) || Lower.Contains(TEXT("erroroutofdevicememory")) || Lower.Contains(TEXT("failed to allocate"))
            || Lower.Contains(TEXT("cudamalloc failed")) || Lower.Contains(TEXT("not enough memory"));
        if (bOutOfMemory && Job.MemoryLevel < 3)
        {
            // Not enough memory is never the end: retry with lighter placement (slower), down to the CPU.
            static const TCHAR* const Levels[] = { TEXT(""), TEXT("poids en RAM"), TEXT("encodeurs et VAE sur le CPU"), TEXT("tout sur le CPU") };
            ++Job.MemoryLevel;
            FUEAssistRunLogger::Append(FString::Printf(TEXT("sd-cli: mémoire insuffisante, nouvel essai niveau %d (%s)."), Job.MemoryLevel, Levels[Job.MemoryLevel]));
            FFileHelper::SaveStringToFile(Output, *SdCliLogPath(), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
            ClosePipesAndProcess();
            Output.Reset();
            SetStatus(FString::Printf(TEXT("Image locale : mémoire insuffisante, nouvel essai plus lent (%s)..."), Levels[Job.MemoryLevel]));
            Launch(JobBackend);
            return false;
        }
        FString Hint;
        if (bOutOfMemory)
        {
            Hint = TEXT("Mémoire insuffisante même sur le CPU : réduis la taille de l'image ou utilise un modèle plus léger (SD 1.5, SD-Turbo, version GGUF quantifiée). ");
        }
        else if (Lower.Contains(TEXT("get sd version")) || Lower.Contains(TEXT("unknown")) || Lower.Contains(TEXT("load tensors")))
        {
            Hint = TEXT("Modèle non reconnu ou incomplet : pour Flux, SD3, Qwen-Image et Z-Image, remplis les champs Avancé (modèle de diffusion, VAE, encodeurs). ");
        }
        Result.Error = FString::Printf(TEXT("%sstable-diffusion.cpp a échoué (code %d). Fin de la sortie :\n%s"), *Hint, ReturnCode, *Output.Right(1500));
    }
    Ticker.Reset();
    Finish(MoveTemp(Result));
    return false;
}

void FLocalImageGenerator::Cancel()
{
    if (!bBusy)
    {
        return;
    }
    if (Process.IsValid() && FPlatformProcess::IsProcRunning(Process))
    {
        FPlatformProcess::TerminateProc(Process, true);
    }
    if (Ticker.IsValid())
    {
        FTSTicker::RemoveTicker(Ticker);
        Ticker.Reset();
    }
    FUEAssistMediaResult Result;
    Result.bCancelled = true;
    Result.Error = TEXT("Génération d'image annulée.");
    Finish(MoveTemp(Result));
}

void FLocalImageGenerator::Finish(FUEAssistMediaResult&& Result)
{
    if (!bBusy)
    {
        return;
    }
    bBusy = false;
    ++JobGeneration;
    ClosePipesAndProcess();
    if (!Output.IsEmpty())
    {
        FFileHelper::SaveStringToFile(Output, *SdCliLogPath(), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
    }
    if (Governor.IsValid())
    {
        Governor->Release(EUEAssistGpuClient::LocalImage);
    }
    FUEAssistMediaCallback Callback = MoveTemp(OnDone);
    OnDone = nullptr;
    OnStatus = nullptr;
    if (Callback)
    {
        Callback(Result);
    }
}
