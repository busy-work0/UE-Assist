#include "Core/UEAssistTuning.h"

#include "Internationalization/Regex.h"

namespace UEAssist::Tuning
{
    bool HasOption(const FString& HelpText, const FString& Option)
    {
        int32 From = 0;
        while (true)
        {
            const int32 Found = HelpText.Find(Option, ESearchCase::CaseSensitive, ESearchDir::FromStart, From);
            if (Found == INDEX_NONE)
            {
                return false;
            }
            const int32 End = Found + Option.Len();
            const bool bStartOk = Found == 0 || FChar::IsWhitespace(HelpText[Found - 1]) || HelpText[Found - 1] == TEXT(',');
            const bool bEndOk = End >= HelpText.Len() || FChar::IsWhitespace(HelpText[End]) || HelpText[End] == TEXT(',') || HelpText[End] == TEXT('=');
            if (bStartOk && bEndOk)
            {
                return true;
            }
            From = End;
        }
    }

    FUEAssistServerCaps ParseHelp(const FString& HelpText)
    {
        FUEAssistServerCaps Caps;
        Caps.bIsServer = HasOption(HelpText, TEXT("--port")) && HasOption(HelpText, TEXT("--host"));
        Caps.bListDevices = HasOption(HelpText, TEXT("--list-devices"));
        Caps.bLogFile = HasOption(HelpText, TEXT("--log-file"));
        Caps.bNoUi = HasOption(HelpText, TEXT("--no-ui"));
        Caps.bNoWebUi = HasOption(HelpText, TEXT("--no-webui"));
        Caps.bKvCacheType = HasOption(HelpText, TEXT("--cache-type-k"));
        Caps.bFitTarget = HasOption(HelpText, TEXT("--fit-target"));
        Caps.bReasoningBudget = HasOption(HelpText, TEXT("--reasoning-budget"));

        const int32 FlashPos = HelpText.Find(TEXT("--flash-attn"));
        if (FlashPos != INDEX_NONE)
        {
            int32 LineEnd = HelpText.Find(TEXT("\n"), ESearchCase::CaseSensitive, ESearchDir::FromStart, FlashPos);
            if (LineEnd == INDEX_NONE)
            {
                LineEnd = HelpText.Len();
            }
            const FString Line = HelpText.Mid(FlashPos, LineEnd - FlashPos);
            Caps.bFlashAttnValue = Line.Contains(TEXT("auto"));
            Caps.bFlashAttnFlag = !Caps.bFlashAttnValue;
        }
        return Caps;
    }

    TArray<FUEAssistDeviceInfo> ParseListDevices(const FString& Output)
    {
        TArray<FUEAssistDeviceInfo> Devices;
        TArray<FString> Lines;
        Output.ParseIntoArrayLines(Lines);
        for (const FString& RawLine : Lines)
        {
            const FString Line = RawLine.TrimStartAndEnd();
            if (!Line.Contains(TEXT("MiB free")))
            {
                continue;
            }

            int32 Colon = INDEX_NONE;
            int32 Open = INDEX_NONE;
            int32 Close = INDEX_NONE;
            if (!Line.FindChar(TEXT(':'), Colon) || !Line.FindLastChar(TEXT('('), Open) || !Line.FindLastChar(TEXT(')'), Close) || Close < Open)
            {
                continue;
            }

            TArray<FString> Parts;
            Line.Mid(Open + 1, Close - Open - 1).ParseIntoArray(Parts, TEXT(","), true);
            if (Parts.Num() < 2)
            {
                continue;
            }

            FUEAssistDeviceInfo Device;
            Device.Name = Line.Left(Colon).TrimStartAndEnd();
            Device.Description = Line.Mid(Colon + 1, Open - Colon - 1).TrimStartAndEnd();
            Device.TotalMiB = FCString::Atoi64(*Parts[0].TrimStartAndEnd());
            Device.FreeMiB = FCString::Atoi64(*Parts[1].TrimStartAndEnd());
            if (Device.TotalMiB > 0 && !Device.Name.StartsWith(TEXT("CPU")))
            {
                Devices.Add(Device);
            }
        }
        return Devices;
    }

    TArray<FUEAssistDeviceInfo> ParseNvidiaSmi(const FString& Output)
    {
        TArray<FUEAssistDeviceInfo> Devices;
        TArray<FString> Lines;
        Output.ParseIntoArrayLines(Lines);
        for (const FString& Line : Lines)
        {
            TArray<FString> Parts;
            Line.ParseIntoArray(Parts, TEXT(","), true);
            if (Parts.Num() < 3 || !Parts[1].TrimStartAndEnd().IsNumeric() || !Parts[2].TrimStartAndEnd().IsNumeric())
            {
                continue;
            }
            FUEAssistDeviceInfo Device;
            Device.Description = Parts[0].TrimStartAndEnd();
            Device.TotalMiB = FCString::Atoi64(*Parts[1].TrimStartAndEnd());
            Device.FreeMiB = FCString::Atoi64(*Parts[2].TrimStartAndEnd());
            Devices.Add(Device);
        }
        return Devices;
    }

    int32 ProfileContext(EUEAssistPerformanceProfile Profile)
    {
        switch (Profile)
        {
        case EUEAssistPerformanceProfile::Fast: return 4096;
        case EUEAssistPerformanceProfile::Quality: return 16384;
        default: return 8192;
        }
    }

    double KvBytesPerElement(const FString& CacheType)
    {
        if (CacheType == TEXT("q8_0")) { return 34.0 / 32.0; }
        if (CacheType == TEXT("q4_0")) { return 18.0 / 32.0; }
        if (CacheType == TEXT("f32")) { return 4.0; }
        return 2.0;
    }

    FUEAssistTuning Compute(const FUEAssistTuningInput& In)
    {
        FUEAssistTuning T;
        const FUEAssistGgufInfo& Model = In.Model;
        T.TotalLayers = Model.BlockCount;

        int32 Context = In.ContextOverride > 0 ? In.ContextOverride : ProfileContext(In.Profile);
        if (Model.ContextLength > 0)
        {
            Context = FMath::Min(Context, Model.ContextLength);
        }
        if (In.FallbackLevel >= 1)
        {
            Context = FMath::Max(2048, Context / 2);
        }
        if (In.FallbackLevel >= 2 && In.Profile != EUEAssistPerformanceProfile::Quality)
        {
            // Fast/Balanced already quantize the KV cache: level 2 halves the context again instead of repeating level 1.
            Context = FMath::Max(2048, Context / 2);
        }
        T.ContextSize = FMath::Max(512, (Context / 256) * 256);
        T.Reasons.Add(FString::Printf(TEXT("Contexte %d tokens%s."), T.ContextSize, In.ContextOverride > 0 ? TEXT(" (manuel)") : TEXT(" (profil)")));

        const bool bCanQuantize = In.Caps.bKvCacheType && (In.Caps.bFlashAttnValue || In.Caps.bFlashAttnFlag);
        const bool bWantQuantized = In.Profile != EUEAssistPerformanceProfile::Quality || In.FallbackLevel >= 2;
        if (bCanQuantize && bWantQuantized)
        {
            T.KvCacheType = TEXT("q8_0");
            T.bForceFlashAttention = true;
            T.Reasons.Add(TEXT("Cache KV q8_0 + flash attention (mémoire du contexte divisée par ~2)."));
        }

        T.Threads = In.ThreadsOverride > 0 ? In.ThreadsOverride : FMath::Max(1, In.PhysicalCores - 2);

        constexpr double MiB = 1024.0 * 1024.0;
        const double LayerMiB = static_cast<double>(Model.AverageLayerBytes()) / MiB;
        const double KvLayerMiB = static_cast<double>(Model.HeadCountKv) * static_cast<double>(Model.KeyLength + Model.ValueLength)
            * KvBytesPerElement(T.KvCacheType) * static_cast<double>(T.ContextSize) / MiB;
        const double ComputeMiB = 350.0 + static_cast<double>(T.ContextSize) * 0.03;
        const double MarginMiB = FMath::Max(0.0f, In.MarginGB) * 1024.0;

        if (In.bHasGpu && Model.BlockCount > 0)
        {
            const double Budget = static_cast<double>(In.Gpu.FreeMiB) - MarginMiB - ComputeMiB;
            const double PerLayer = FMath::Max(1.0, LayerMiB + KvLayerMiB);
            T.EstimatedGpuLayers = FMath::Clamp(FMath::FloorToInt32(Budget / PerLayer), 0, Model.BlockCount);
            T.Reasons.Add(FString::Printf(TEXT("VRAM libre %lld Mio - marge Unreal %.0f - calcul %.0f = budget %.0f Mio ; couche %.0f Mio + cache KV %.1f Mio -> %d/%d couches."),
                In.Gpu.FreeMiB, MarginMiB, ComputeMiB, Budget, LayerMiB, KvLayerMiB, T.EstimatedGpuLayers, Model.BlockCount));
        }

        if (In.GpuLayersOverride >= 0)
        {
            T.GpuLayers = In.GpuLayersOverride;
            T.Reasons.Add(FString::Printf(TEXT("Couches GPU fixées manuellement : %d."), T.GpuLayers));
        }
        else if (In.FallbackLevel >= 4)
        {
            T.GpuLayers = 0;
            T.Reasons.Add(TEXT("Repli après manque de mémoire : CPU seul."));
        }
        else if (In.bDevicesProbed && !In.bHasGpu)
        {
            T.GpuLayers = 0;
            T.Reasons.Add(TEXT("Aucun GPU détecté par llama-server : CPU seul."));
        }
        else if (In.Caps.bFitTarget && In.FallbackLevel < 3)
        {
            T.bUseFit = true;
            T.FitTargetMiB = FMath::RoundToInt32(MarginMiB) + static_cast<int32>(FMath::Max<int64>(0, In.OtherProcessesMiB));
            T.Reasons.Add(In.OtherProcessesMiB > 0
                ? FString::Printf(TEXT("Couches GPU ajustées par llama.cpp (--fit) : marge %d Mio = %.0f pour Unreal + %lld déjà utilisés par les autres applications."), T.FitTargetMiB, MarginMiB, In.OtherProcessesMiB)
                : FString::Printf(TEXT("Couches GPU ajustées par llama.cpp (--fit) en gardant %d Mio libres pour Unreal."), T.FitTargetMiB));
        }
        else if (T.EstimatedGpuLayers >= 0)
        {
            T.GpuLayers = In.FallbackLevel >= 3 ? FMath::FloorToInt32(T.EstimatedGpuLayers * 0.75f) : T.EstimatedGpuLayers;
            if (In.FallbackLevel >= 3)
            {
                T.Reasons.Add(FString::Printf(TEXT("Repli : 25 %% de couches GPU en moins (%d)."), T.GpuLayers));
            }
        }
        else
        {
            T.Reasons.Add(TEXT("VRAM inconnue : couches GPU laissées au choix de llama.cpp."));
        }

        if (In.bHasGpu && T.EstimatedGpuLayers >= 0 && Model.BlockCount > 0 && In.GpuLayersOverride < 0)
        {
            const int32 Percent = FMath::RoundToInt32(100.0f * T.EstimatedGpuLayers / Model.BlockCount);
            if (Percent < 50)
            {
                T.Advice = FString::Printf(TEXT("Environ %d %% du modèle tient en VRAM : un modèle plus petit ou une quantification plus légère serait nettement plus rapide."), Percent);
            }
        }
        if (Model.ExpertCount > 0)
        {
            T.Advice += (T.Advice.IsEmpty() ? TEXT("") : TEXT(" ")) + FString(TEXT("Modèle MoE : les experts peuvent rester en RAM avec l'option --n-cpu-moe de llama-server."));
        }
        return T;
    }

    FString BuildServerArguments(const FUEAssistTuning& T, const FUEAssistServerCaps& Caps, const FString& ModelPath, int32 Port, const FString& LogFile, bool bDisableThinking)
    {
        FString Args = FString::Printf(TEXT("-m \"%s\" --host 127.0.0.1 --port %d -c %d -t %d"), *ModelPath, Port, T.ContextSize, T.Threads);
        if (T.GpuLayers >= 0)
        {
            const bool bAll = T.TotalLayers > 0 && T.GpuLayers >= T.TotalLayers;
            Args += FString::Printf(TEXT(" -ngl %d"), bAll ? 999 : T.GpuLayers);
        }
        if (T.bUseFit)
        {
            Args += FString::Printf(TEXT(" --fit on --fit-target %d"), T.FitTargetMiB);
        }
        if (T.KvCacheType != TEXT("f16"))
        {
            Args += FString::Printf(TEXT(" -ctk %s -ctv %s"), *T.KvCacheType, *T.KvCacheType);
        }
        if (T.bForceFlashAttention)
        {
            Args += Caps.bFlashAttnValue ? TEXT(" -fa on") : TEXT(" -fa");
        }
        if (Caps.bNoUi)
        {
            Args += TEXT(" --no-ui");
        }
        else if (Caps.bNoWebUi)
        {
            Args += TEXT(" --no-webui");
        }
        if (bDisableThinking && Caps.bReasoningBudget)
        {
            Args += TEXT(" --reasoning-budget 0");
        }
        if (Caps.bLogFile && !LogFile.IsEmpty())
        {
            Args += FString::Printf(TEXT(" --log-file \"%s\""), *LogFile);
        }
        return Args;
    }

    bool ParseOffloadedLayers(const FString& LogText, int32& OutOffloaded, int32& OutTotal)
    {
        const FRegexPattern Pattern(TEXT("offloaded (\\d+)/(\\d+) layers to GPU"));
        FRegexMatcher Matcher(Pattern, LogText);
        bool bFound = false;
        while (Matcher.FindNext())
        {
            OutOffloaded = FCString::Atoi(*Matcher.GetCaptureGroup(1));
            OutTotal = FCString::Atoi(*Matcher.GetCaptureGroup(2));
            bFound = true;
        }
        return bFound;
    }

    bool LooksLikeOutOfMemory(const FString& LogText)
    {
        for (const TCHAR* Needle : { TEXT("out of memory"), TEXT("failed to allocate"), TEXT("unable to allocate"), TEXT("cudamalloc failed"), TEXT("erroroutofdevicememory"), TEXT("not enough memory") })
        {
            if (LogText.Contains(Needle, ESearchCase::IgnoreCase))
            {
                return true;
            }
        }
        return false;
    }

    float RequestTimeout(int32 MaxTokens, double TokensPerSecond, float MaxSeconds)
    {
        const float Ceiling = FMath::Max(60.0f, MaxSeconds);
        if (TokensPerSecond <= 0.0)
        {
            return Ceiling;
        }
        const float Estimate = static_cast<float>(MaxTokens / TokensPerSecond * 1.5 + 60.0);
        return FMath::Clamp(Estimate, 60.0f, Ceiling);
    }
}
