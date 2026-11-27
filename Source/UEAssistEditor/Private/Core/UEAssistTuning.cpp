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
        Caps.bMmproj = HasOption(HelpText, TEXT("--mmproj"));
        Caps.bApiKey = HasOption(HelpText, TEXT("--api-key"));
        Caps.bReasoningBudget = HasOption(HelpText, TEXT("--reasoning-budget"));
        Caps.bSpecDraft = HasOption(HelpText, TEXT("--spec-draft-model")) && HasOption(HelpText, TEXT("--spec-draft-ngl")) && HasOption(HelpText, TEXT("--spec-draft-n-max"));
        Caps.bSpecDraftCacheType = HasOption(HelpText, TEXT("--spec-draft-type-k")) && HasOption(HelpText, TEXT("--spec-draft-type-v"));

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

    double ComputeBufferMiB(int32 ContextSize)
    {
        return 350.0 + static_cast<double>(ContextSize) * 0.03;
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
        const double ComputeMiB = ComputeBufferMiB(T.ContextSize);
        const double MarginMiB = FMath::Max(0.0f, In.MarginGB) * 1024.0;

        if (In.bHasGpu && Model.BlockCount > 0)
        {
            const double Budget = static_cast<double>(In.Gpu.FreeMiB) - MarginMiB - ComputeMiB - static_cast<double>(FMath::Max<int64>(0, In.ExtraGpuMiB))
                - static_cast<double>(FMath::Max<int64>(0, In.DraftGpuMiB));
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
            // Only the Unreal margin and the other applications: llama.cpp b12810 counts the rest itself (--fit measures the
            // draft model as its "extra model", llama-server adds the vision projector to the fit target). Adding them here
            // reserved their VRAM twice and moved model layers to the CPU for nothing.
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
        if (In.ExtraGpuMiB > 0)
        {
            T.Reasons.Add(FString::Printf(TEXT("Projecteur vision chargé : %lld Mio réservés."), In.ExtraGpuMiB));
        }

        // Where the weights go: GPU layers first, the rest in RAM, and what RAM cannot hold is read from the disk
        // (llama.cpp memory-maps the GGUF file).
        if (Model.FileSize > 0)
        {
            const double ModelMiB = static_cast<double>(Model.FileSize) / MiB;
            double GpuShare = 0.0;
            if (In.bHasGpu && Model.BlockCount > 0 && T.GpuLayers != 0)
            {
                const int32 Layers = T.GpuLayers > 0 ? FMath::Min(T.GpuLayers, Model.BlockCount) : FMath::Max(0, T.EstimatedGpuLayers);
                GpuShare = FMath::Min(ModelMiB, LayerMiB * Layers);
            }
            const double RestMiB = FMath::Max(0.0, ModelMiB - GpuShare);
            const double RamRoom = In.FreeRamMiB > 0 ? static_cast<double>(In.FreeRamMiB) * 0.9 : RestMiB;
            T.GpuMiB = GpuShare;
            T.RamMiB = FMath::Min(RestMiB, RamRoom);
            T.DiskMiB = FMath::Max(0.0, RestMiB - RamRoom);
            T.Reasons.Add(FString::Printf(TEXT("Répartition estimée : %.1f Go sur le GPU, %.1f Go en RAM, %.1f Go lus depuis le disque%s."),
                T.GpuMiB / 1024.0, T.RamMiB / 1024.0, T.DiskMiB / 1024.0,
                In.FreeRamMiB > 0 ? *FString::Printf(TEXT(" (%.1f Go de RAM libre)"), In.FreeRamMiB / 1024.0) : TEXT("")));

            T.EstimatedTokensPerSecond = EstimateTokensPerSecond(Model, T.GpuMiB, T.RamMiB, T.DiskMiB);
            if (T.EstimatedTokensPerSecond > 0.0)
            {
                T.SpeedSummary = FString::Printf(TEXT("vitesse estimée ~%.1f tokens/s : une réponse de 300 tokens prend environ %s (plus la lecture de la demande)"),
                    T.EstimatedTokensPerSecond, *FormatDuration(300.0 / T.EstimatedTokensPerSecond));
                T.Reasons.Add(FString::Printf(TEXT("Vitesse estimée ~%.1f tokens/s."), T.EstimatedTokensPerSecond));
            }
            T.bSlow = T.DiskMiB > 256.0 || (T.EstimatedTokensPerSecond > 0.0 && T.EstimatedTokensPerSecond < 2.0);
            if (T.DiskMiB > 256.0)
            {
                T.Advice += (T.Advice.IsEmpty() ? TEXT("") : TEXT(" ")) + FString::Printf(
                    TEXT("Environ %.1f Go du modèle ne tiennent ni en VRAM ni en RAM libres : llama.cpp les relit depuis le disque (fichier mappé). Ça fonctionne, mais beaucoup plus lentement : ferme des applications ou prends une quantification plus légère."),
                    T.DiskMiB / 1024.0);
            }
            if (T.bSlow && !T.SpeedSummary.IsEmpty())
            {
                T.Advice += FString(T.Advice.IsEmpty() ? TEXT("") : TEXT(" ")) + TEXT("Modèle lent sur ce PC : ") + T.SpeedSummary + TEXT(".");
            }
        }
        return T;
    }

    FString BuildServerArguments(const FUEAssistTuning& T, const FUEAssistServerCaps& Caps, const FString& ModelPath, int32 Port, const FString& LogFile, bool bDisableThinking, const FString& ProjectorPath, const FString& ApiKey, const FString& DraftPath, int32 DraftMax)
    {
        FString Args = FString::Printf(TEXT("-m \"%s\" --host 127.0.0.1 --port %d -c %d -t %d"), *ModelPath, Port, T.ContextSize, T.Threads);
        if (!ProjectorPath.IsEmpty())
        {
            Args += FString::Printf(TEXT(" --mmproj \"%s\""), *ProjectorPath);
        }
        if (Caps.bSpecDraft && !DraftPath.IsEmpty() && DraftMax > 0)
        {
            // Every draft layer on the GPU (its VRAM is in the --fit margin), DraftMax tokens per step. The speculative type
            // is detected by llama.cpp from the draft's metadata (--spec-type is not passed).
            Args += FString::Printf(TEXT(" --spec-draft-model \"%s\" --spec-draft-ngl 999 --spec-draft-n-max %d"), *DraftPath, DraftMax);
            if (Caps.bSpecDraftCacheType && T.KvCacheType != TEXT("f16"))
            {
                Args += FString::Printf(TEXT(" --spec-draft-type-k %s --spec-draft-type-v %s"), *T.KvCacheType, *T.KvCacheType);
            }
        }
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
        if (Caps.bApiKey && !ApiKey.IsEmpty())
        {
            Args += FString::Printf(TEXT(" --api-key %s"), *ApiKey);
        }
        if (Caps.bLogFile && !LogFile.IsEmpty())
        {
            Args += FString::Printf(TEXT(" --log-file \"%s\""), *LogFile);
        }
        return Args;
    }

    bool ParseOffloadedLayers(const FString& LogText, int32& OutOffloaded, int32& OutTotal, int32 ModelBlocks)
    {
        const FRegexPattern Pattern(TEXT("offloaded (\\d+)/(\\d+) layers to GPU"));
        FRegexMatcher Matcher(Pattern, LogText);
        bool bFound = false;
        bool bModelFound = false;
        while (Matcher.FindNext())
        {
            const int32 Offloaded = FCString::Atoi(*Matcher.GetCaptureGroup(1));
            const int32 Total = FCString::Atoi(*Matcher.GetCaptureGroup(2));
            // llama.cpp counts the output layer: a model of N blocks prints N + 1.
            const bool bModel = ModelBlocks > 0 && (Total == ModelBlocks + 1 || Total == ModelBlocks);
            if (bModel || !bModelFound)
            {
                OutOffloaded = Offloaded;
                OutTotal = Total;
                bModelFound = bModelFound || bModel;
            }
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

    FString DescribeLoadFailure(const FString& LogText)
    {
        const FRegexPattern ArchPattern(TEXT("unknown model architecture: '([^']+)'"));
        FRegexMatcher ArchMatcher(ArchPattern, LogText);
        if (ArchMatcher.FindNext())
        {
            return FString::Printf(TEXT("Ce modèle utilise l'architecture « %s », que cette version de llama.cpp ne connaît pas encore : mets llama.cpp à jour (bouton Assistant > Mettre à jour llama.cpp, ou Tools/Get-LlamaCpp.ps1 -Tag latest), ou choisis un autre modèle."),
                *ArchMatcher.GetCaptureGroup(1));
        }
        if (LogText.Contains(TEXT("failed to load multimodal model"), ESearchCase::IgnoreCase) || LogText.Contains(TEXT("clip_model_load"), ESearchCase::IgnoreCase)
            || LogText.Contains(TEXT("failed to load mmproj"), ESearchCase::IgnoreCase))
        {
            return TEXT("Le projecteur vision (mmproj) ne correspond pas à ce modèle ou est trop récent pour ce llama.cpp : le modèle est relancé sans la vision.");
        }
        for (const TCHAR* Needle : { TEXT("not within the file bounds"), TEXT("not within file bounds"), TEXT("failed to read tensor"), TEXT("invalid magic"), TEXT("failed to read magic"), TEXT("tensor data is not") })
        {
            if (LogText.Contains(Needle, ESearchCase::IgnoreCase))
            {
                return TEXT("Le fichier GGUF semble incomplet ou abîmé (téléchargement interrompu ?) : télécharge-le de nouveau.");
            }
        }
        if (LogText.Contains(TEXT("unsupported gguf version"), ESearchCase::IgnoreCase) || LogText.Contains(TEXT("unknown type"), ESearchCase::IgnoreCase))
        {
            return TEXT("Format GGUF plus récent que cette version de llama.cpp : mets llama.cpp à jour (Assistant > Mettre à jour llama.cpp).");
        }
        return FString();
    }

    double ParseBillions(const FString& Text)
    {
        // "8x7B" (mixture of experts), then "9B", "0.6B", "1.5b" bounded by a non-alphanumeric character.
        const FRegexPattern Experts(TEXT("(?:^|[^A-Za-z0-9.])(\\d+)x(\\d+(?:\\.\\d+)?)[Bb](?![A-Za-z0-9])"));
        FRegexMatcher ExpertMatcher(Experts, Text);
        if (ExpertMatcher.FindNext())
        {
            return FCString::Atod(*ExpertMatcher.GetCaptureGroup(1)) * FCString::Atod(*ExpertMatcher.GetCaptureGroup(2));
        }
        const FRegexPattern Plain(TEXT("(?:^|[^A-Za-z0-9.])(\\d+(?:\\.\\d+)?)[Bb](?![A-Za-z0-9])"));
        FRegexMatcher PlainMatcher(Plain, Text);
        double Best = 0.0;
        while (PlainMatcher.FindNext())
        {
            // "Qwen3-30B-A3B": the total size is the largest number.
            Best = FMath::Max(Best, FCString::Atod(*PlainMatcher.GetCaptureGroup(1)));
        }
        return Best;
    }

    double EstimateTokensPerSecond(const FUEAssistGgufInfo& Model, double GpuMiB, double RamMiB, double DiskMiB)
    {
        constexpr double GpuMiBPerSecond = 150.0 * 1024.0;
        constexpr double RamMiBPerSecond = 16.0 * 1024.0;
        constexpr double DiskMiBPerSecond = 1.0 * 1024.0;
        double Seconds = GpuMiB / GpuMiBPerSecond + RamMiB / RamMiBPerSecond + DiskMiB / DiskMiBPerSecond;
        if (Model.ExpertCount > 0 && Model.ExpertUsedCount > 0)
        {
            // Attention and shared weights are read for every token as well: never below 10 % more than the experts' share.
            Seconds *= FMath::Clamp(static_cast<double>(Model.ExpertUsedCount) / Model.ExpertCount + 0.1, 0.0, 1.0);
        }
        return Seconds > 0.0 ? FMath::Min(150.0, 1.0 / Seconds) : 0.0;
    }

    FString FormatDuration(double Seconds)
    {
        const int64 Total = FMath::Max<int64>(1, FMath::RoundToInt64(Seconds));
        if (Total < 60)
        {
            return FString::Printf(TEXT("%lld s"), Total);
        }
        if (Total < 3600)
        {
            return FString::Printf(TEXT("%lld min %02lld s"), Total / 60, Total % 60);
        }
        return FString::Printf(TEXT("%lld h %02lld min"), Total / 3600, (Total % 3600) / 60);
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
