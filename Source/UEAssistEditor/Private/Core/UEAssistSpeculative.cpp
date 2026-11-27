#include "Core/UEAssistSpeculative.h"

#include "AI/UEAssistLlamaBuilds.h"
#include "Core/UEAssistJson.h"
#include "Core/UEAssistModelLibrary.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Internationalization/Regex.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace UEAssist::Speculative
{
    // Nested anonymous namespace: unity builds merge this file with others that have global anonymous helpers.
    namespace
    {
        constexpr double SpecMiB = 1024.0 * 1024.0;
        // Headers read per launch at most (each read is a few MB).
        constexpr int32 MaxCandidateFiles = 12;

        FString& DraftStoreOverride()
        {
            static FString Path;
            return Path;
        }

        // "model-00001-of-00003.gguf": one part of a split model, never a whole model on its own.
        bool IsSplitShard(const FString& Path)
        {
            const FRegexPattern Pattern(TEXT("-\\d{5}-of-\\d{5}$"));
            FRegexMatcher Matcher(Pattern, FPaths::GetBaseFilename(Path));
            return Matcher.FindNext();
        }

        double BillionsOf(const FUEAssistGgufInfo& Info, const FString& Path)
        {
            for (const FString& Source : { Info.SizeLabel, Info.Name, FPaths::GetBaseFilename(Path) })
            {
                const double Billions = UEAssist::Tuning::ParseBillions(Source);
                if (Billions > 0.0)
                {
                    return Billions;
                }
            }
            return 0.0;
        }

        TSharedPtr<FJsonObject> LoadDraftStore()
        {
            FString Text;
            return FFileHelper::LoadFileToString(Text, *GetStorePath()) ? UEAssist::Json::Parse(Text) : nullptr;
        }

        bool ReadDraftRecord(const TSharedPtr<FJsonObject>& Json, FUEAssistDraftRecord& Out)
        {
            if (!Json.IsValid())
            {
                return false;
            }
            double MainSize = 0.0;
            double DraftSize = 0.0;
            Json->TryGetNumberField(TEXT("main_size"), MainSize);
            Json->TryGetNumberField(TEXT("draft_size"), DraftSize);
            Out.MainSize = static_cast<int64>(MainSize);
            Out.DraftSize = static_cast<int64>(DraftSize);
            Json->TryGetBoolField(TEXT("failed"), Out.bFailed);
            Json->TryGetNumberField(TEXT("acceptance"), Out.Acceptance);
            Json->TryGetNumberField(TEXT("steps"), Out.Steps);
            return Out.MainSize > 0 && Out.DraftSize > 0;
        }

        // The stored record of a pair while it still describes these two files, otherwise a fresh one for them.
        FUEAssistDraftRecord StoredRecord(const FString& MainPath, const FString& DraftPath)
        {
            FUEAssistDraftRecord Fresh;
            Fresh.MainSize = IFileManager::Get().FileSize(*MainPath);
            Fresh.DraftSize = IFileManager::Get().FileSize(*DraftPath);
            const TSharedPtr<FJsonObject> Root = LoadDraftStore();
            const TSharedPtr<FJsonObject>* Stored = nullptr;
            FUEAssistDraftRecord Record;
            if (Root.IsValid() && Root->TryGetObjectField(PairKey(MainPath, DraftPath), Stored) && Stored && ReadDraftRecord(*Stored, Record)
                && Record.MainSize == Fresh.MainSize && Record.DraftSize == Fresh.DraftSize)
            {
                return Record;
            }
            return Fresh;
        }

        void SaveDraftRecord(const FString& MainPath, const FString& DraftPath, const FUEAssistDraftRecord& Record)
        {
            if (Record.MainSize <= 0 || Record.DraftSize <= 0)
            {
                return;
            }
            TSharedPtr<FJsonObject> Root = LoadDraftStore();
            if (!Root.IsValid())
            {
                Root = MakeShared<FJsonObject>();
            }
            TSharedRef<FJsonObject> Json = MakeShared<FJsonObject>();
            Json->SetNumberField(TEXT("main_size"), static_cast<double>(Record.MainSize));
            Json->SetNumberField(TEXT("draft_size"), static_cast<double>(Record.DraftSize));
            Json->SetBoolField(TEXT("failed"), Record.bFailed);
            Json->SetNumberField(TEXT("acceptance"), Record.Acceptance);
            Json->SetNumberField(TEXT("steps"), Record.Steps);
            Root->SetObjectField(PairKey(MainPath, DraftPath), Json);
            // Written after answers: atomically, so a torn write never loses a refused pair.
            UEAssist::Json::SaveFile(GetStorePath(), Root.ToSharedRef());
        }
    }

    double ExpectedTokensPerStep(double Acceptance, int32 DraftLength)
    {
        const double A = FMath::Clamp(Acceptance, 0.0, 1.0);
        double Sum = 0.0;
        double Power = 1.0;
        for (int32 Index = 0; Index <= FMath::Max(0, DraftLength); ++Index)
        {
            Sum += Power;
            Power *= A;
        }
        return Sum;
    }

    double Speedup(double Acceptance, int32 DraftLength, double CostRatio)
    {
        return ExpectedTokensPerStep(Acceptance, DraftLength) / (1.0 + FMath::Max(0, DraftLength) * FMath::Max(0.0, CostRatio));
    }

    int32 BestDraftLength(double Acceptance, double CostRatio, double& OutSpeedup)
    {
        int32 Best = 1;
        OutSpeedup = Speedup(Acceptance, 1, CostRatio);
        for (int32 Length = 2; Length <= MaxDraftLength; ++Length)
        {
            const double Value = Speedup(Acceptance, Length, CostRatio);
            if (Value > OutSpeedup)
            {
                Best = Length;
                OutSpeedup = Value;
            }
        }
        return Best;
    }

    double AcceptanceFromRate(double AcceptedPerDrafted, int32 DraftLength)
    {
        const int32 Length = FMath::Max(1, DraftLength);
        const double Target = FMath::Clamp(AcceptedPerDrafted, 0.0, 1.0);
        // r(a) = (E(a, g) - 1) / g rises from 0 (a = 0) to 1 (a = 1): bisection.
        double Low = 0.0;
        double High = 1.0;
        for (int32 Iteration = 0; Iteration < 50; ++Iteration)
        {
            const double Mid = 0.5 * (Low + High);
            if ((ExpectedTokensPerStep(Mid, Length) - 1.0) / Length < Target)
            {
                Low = Mid;
            }
            else
            {
                High = Mid;
            }
        }
        return 0.5 * (Low + High);
    }

    void UpdateAcceptance(FUEAssistDraftRecord& Record, int64 Drafted, int64 Accepted, int32 DraftLength)
    {
        if (Drafted <= 0 || DraftLength <= 0)
        {
            return;
        }
        // p_min = 0 (llama.cpp default): g tokens are drafted per step, so Drafted / g steps measured this rate.
        const double Rate = FMath::Clamp(static_cast<double>(Accepted) / static_cast<double>(Drafted), 0.0, 1.0);
        const double Measured = AcceptanceFromRate(Rate, DraftLength);
        const double Steps = static_cast<double>(Drafted) / DraftLength;
        const bool bKnown = Record.Steps > 0.0;
        const double PriorWeight = bKnown ? Record.Steps : PriorSteps;
        const double PriorValue = bKnown ? Record.Acceptance : PriorAcceptance;
        Record.Acceptance = (PriorValue * PriorWeight + Measured * Steps) / (PriorWeight + Steps);
        Record.Steps = FMath::Min(MaxSteps, PriorWeight + Steps);
    }

    bool SameVocabulary(const FUEAssistGgufInfo& Main, const FUEAssistGgufInfo& Draft)
    {
        if (Main.TokenizerModel.IsEmpty() || Main.TokenizerModel != Draft.TokenizerModel || Main.VocabSize <= 0 || Draft.VocabSize <= 0)
        {
            return false;
        }
        const int32 Common = FMath::Min(Main.VocabSize, Draft.VocabSize);
        const int32 MainDrop = Main.VocabSize - Common;
        const int32 DraftDrop = Draft.VocabSize - Common;
        if (FMath::Max(MainDrop, DraftDrop) > MaxVocabDifference || !Main.VocabPrefixHashes.IsValidIndex(MainDrop) || !Draft.VocabPrefixHashes.IsValidIndex(DraftDrop)
            || Main.VocabPrefixHashes[MainDrop] != Draft.VocabPrefixHashes[DraftDrop])
        {
            return false;
        }
        auto Agree = [](int32 A, int32 B) { return A < 0 || B < 0 || A == B; };
        if (!Agree(Main.AddBos, Draft.AddBos) || !Agree(Main.AddEos, Draft.AddEos) || !Agree(Main.EosTokenId, Draft.EosTokenId))
        {
            return false;
        }
        // The BOS id only matters when the prompt starts with it.
        return (Main.AddBos == 0 && Draft.AddBos == 0) || Agree(Main.BosTokenId, Draft.BosTokenId);
    }

    double ParamRatio(const FUEAssistGgufInfo& Main, const FString& MainPath, const FUEAssistGgufInfo& Draft, const FString& DraftPath)
    {
        const double MainBillions = BillionsOf(Main, MainPath);
        const double DraftBillions = BillionsOf(Draft, DraftPath);
        if (MainBillions > 0.0 && DraftBillions > 0.0)
        {
            return DraftBillions / MainBillions;
        }
        return Main.FileSize > 0 ? static_cast<double>(Draft.FileSize) / static_cast<double>(Main.FileSize) : 1.0;
    }

    double CostRatio(const FUEAssistGgufInfo& Main, const FUEAssistGgufInfo& Draft)
    {
        const double MainSpeed = UEAssist::Tuning::EstimateTokensPerSecond(Main, static_cast<double>(Main.FileSize) / SpecMiB, 0.0, 0.0);
        const double DraftSpeed = UEAssist::Tuning::EstimateTokensPerSecond(Draft, static_cast<double>(Draft.FileSize) / SpecMiB, 0.0, 0.0);
        return MainSpeed > 0.0 && DraftSpeed > 0.0 ? MainSpeed / DraftSpeed : 1.0;
    }

    double KvCacheMiB(const FUEAssistGgufInfo& Model, int32 ContextSize, const FString& CacheType)
    {
        return static_cast<double>(Model.BlockCount) * static_cast<double>(Model.HeadCountKv) * static_cast<double>(Model.KeyLength + Model.ValueLength)
            * UEAssist::Tuning::KvBytesPerElement(CacheType) * static_cast<double>(ContextSize) / SpecMiB;
    }

    double DraftVramMiB(const FUEAssistGgufInfo& Draft, int32 ContextSize, const FString& CacheType)
    {
        return static_cast<double>(Draft.FileSize) / SpecMiB + KvCacheMiB(Draft, ContextSize, CacheType) + 128.0 + static_cast<double>(Draft.VocabSize) / 512.0;
    }

    TArray<FUEAssistDraftCandidate> FindCandidates(const FString& MainPath, int64 MainSize, const TArray<FString>& RecentModels)
    {
        TArray<FUEAssistDraftCandidate> Candidates;
        if (MainPath.IsEmpty() || MainSize <= 0 || IsSplitShard(MainPath))
        {
            return Candidates;
        }
        const FString Main = FPaths::ConvertRelativePathToFull(MainPath);
        const FString Dir = FPaths::GetPath(Main);
        TArray<FString> Names;
        IFileManager::Get().FindFiles(Names, *FPaths::Combine(Dir, TEXT("*.gguf")), true, false);
        TArray<FString> Paths;
        for (const FString& Name : Names)
        {
            Paths.Add(FPaths::Combine(Dir, Name));
        }
        Paths.Append(RecentModels);

        TArray<TPair<int64, FString>> Sized;
        for (const FString& Raw : Paths)
        {
            const FString Path = FPaths::ConvertRelativePathToFull(Raw.TrimStartAndEnd());
            if (!FPaths::GetExtension(Path).Equals(TEXT("gguf"), ESearchCase::IgnoreCase) || Path.Equals(Main, ESearchCase::IgnoreCase)
                || UEAssist::LlamaBuilds::IsProjectorFile(Path) || IsSplitShard(Path)
                || Sized.ContainsByPredicate([&Path](const TPair<int64, FString>& Known) { return Known.Value.Equals(Path, ESearchCase::IgnoreCase); }))
            {
                continue;
            }
            const int64 Size = IFileManager::Get().FileSize(*Path);
            if (Size > 0 && Size * 4 <= MainSize)
            {
                Sized.Emplace(Size, Path);
            }
        }
        // Largest first: when the folder holds many, the drafts most likely to agree with the model are read.
        Sized.Sort([](const TPair<int64, FString>& A, const TPair<int64, FString>& B) { return A.Key > B.Key; });
        for (int32 Index = 0; Index < Sized.Num() && Index < MaxCandidateFiles; ++Index)
        {
            FUEAssistDraftCandidate Candidate;
            Candidate.Path = Sized[Index].Value;
            Candidate.Info = UEAssist::Gguf::ReadInfo(Candidate.Path);
            if (Candidate.Info.bValid && Candidate.Info.VocabSize > 0)
            {
                Candidates.Add(MoveTemp(Candidate));
            }
        }
        return Candidates;
    }

    FUEAssistDraftPlan Plan(const FUEAssistTuningInput& In, const FString& MainPath, bool bProjectorLoaded,
        TFunctionRef<TArray<FUEAssistDraftCandidate>()> FindDrafts, const TMap<FString, FUEAssistDraftRecord>& Records)
    {
        FUEAssistDraftPlan Result;
        const FUEAssistGgufInfo& Main = In.Model;
        if (!Main.bValid || Main.FileSize <= 0 || bProjectorLoaded || !In.Caps.bSpecDraft || In.GpuLayersOverride >= 0
            || In.FallbackLevel > 0 || !In.bHasGpu || In.Gpu.FreeMiB <= 0)
        {
            return Result;
        }

        // Same budget as the offload formula, but against the whole file (embeddings and output included) and the whole
        // KV cache: a draft is only considered when the model already sits entirely on the GPU.
        const FUEAssistTuning Base = UEAssist::Tuning::Compute(In);
        const double Budget = static_cast<double>(In.Gpu.FreeMiB) - FMath::Max(0.0f, In.MarginGB) * 1024.0
            - UEAssist::Tuning::ComputeBufferMiB(Base.ContextSize) - static_cast<double>(FMath::Max<int64>(0, In.ExtraGpuMiB));
        const double MainNeed = static_cast<double>(Main.FileSize) / SpecMiB + KvCacheMiB(Main, Base.ContextSize, Base.KvCacheType);
        if (Budget < MainNeed)
        {
            return Result;
        }

        struct FScored
        {
            const FUEAssistDraftCandidate* Candidate = nullptr;
            double Ratio = 0.0;
            double Cost = 1.0;
            double Acceptance = PriorAcceptance;
            bool bMeasured = false;
            int32 Length = 1;
            double Gain = 1.0;
            double NeedMiB = 0.0;
        };
        // The draft KV cache follows the model's type when this llama-server can set it (-ctkd/-ctvd), f16 otherwise.
        const FString DraftCache = In.Caps.bSpecDraftCacheType ? Base.KvCacheType : FString(TEXT("f16"));
        const TArray<FUEAssistDraftCandidate> Candidates = FindDrafts();
        TArray<FScored> Scored;
        for (const FUEAssistDraftCandidate& Candidate : Candidates)
        {
            const FUEAssistGgufInfo& Draft = Candidate.Info;
            if (UEAssist::ModelLibrary::ClassifyRoots(Draft.TensorRoots, Draft.Architecture, Draft.BlockCount > 0) != EUEAssistModelFileKind::TextModel
                || !SameVocabulary(Main, Draft))
            {
                continue;
            }
            FScored Entry;
            Entry.Candidate = &Candidate;
            Entry.Ratio = ParamRatio(Main, MainPath, Draft, Candidate.Path);
            if (Entry.Ratio > MaxParamRatio)
            {
                continue;
            }
            const FUEAssistDraftRecord* Record = Records.Find(PairKey(MainPath, Candidate.Path));
            if (Record && Record->MainSize == Main.FileSize && Record->DraftSize == Draft.FileSize)
            {
                if (Record->bFailed)
                {
                    continue;
                }
                if (Record->Steps > 0.0)
                {
                    Entry.Acceptance = Record->Acceptance;
                    Entry.bMeasured = true;
                }
            }
            Entry.Cost = CostRatio(Main, Draft);
            Entry.Length = BestDraftLength(Entry.Acceptance, Entry.Cost, Entry.Gain);
            Entry.NeedMiB = DraftVramMiB(Draft, Base.ContextSize, DraftCache);
            Scored.Add(Entry);
        }
        if (Scored.IsEmpty())
        {
            return Result;
        }

        // Best expected gain first; on a tie (to 1 %), the larger draft, which usually agrees more often with the model.
        Scored.Sort([](const FScored& A, const FScored& B)
        {
            const int32 GainA = FMath::RoundToInt32(A.Gain * 100.0);
            const int32 GainB = FMath::RoundToInt32(B.Gain * 100.0);
            return GainA != GainB ? GainA > GainB : A.Candidate->Info.FileSize > B.Candidate->Info.FileSize;
        });
        for (const FScored& Entry : Scored)
        {
            if (Entry.Gain < MinSpeedup || Budget < MainNeed + Entry.NeedMiB)
            {
                continue;
            }
            Result.DraftPath = Entry.Candidate->Path;
            Result.DraftMax = Entry.Length;
            Result.GpuMiB = static_cast<int64>(FMath::CeilToDouble(Entry.NeedMiB));
            Result.CostRatio = Entry.Cost;
            Result.Acceptance = Entry.Acceptance;
            Result.Speedup = Entry.Gain;
            Result.Reason = FString::Printf(TEXT("Décodage spéculatif : brouillon %s (%.0f %% des paramètres, coût relatif %.2f, acceptation %s %.0f %%) : %d tokens proposés par étape, gain attendu x%.2f ; %lld Mio de VRAM réservés."),
                *FPaths::GetCleanFilename(Entry.Candidate->Path), Entry.Ratio * 100.0, Entry.Cost, Entry.bMeasured ? TEXT("mesurée") : TEXT("supposée"),
                Entry.Acceptance * 100.0, Entry.Length, Entry.Gain, Result.GpuMiB);
            return Result;
        }
        const FScored& Best = Scored[0];
        const FString Name = FPaths::GetCleanFilename(Best.Candidate->Path);
        Result.Reason = Best.Gain < MinSpeedup
            ? FString::Printf(TEXT("Décodage spéculatif inutile avec %s : gain attendu x%.2f seulement (acceptation %.0f %%, coût relatif %.2f)."),
                *Name, Best.Gain, Best.Acceptance * 100.0, Best.Cost)
            : FString::Printf(TEXT("Décodage spéculatif écarté : %s (%.0f Mio) ne tient pas en VRAM à côté du modèle entier (%.0f Mio disponibles, %.0f pour le modèle)."),
                *Name, Best.NeedMiB, Budget, MainNeed);
        return Result;
    }

    bool LogBlamesDraft(const FString& LogText)
    {
        for (const TCHAR* Needle : { TEXT("failed to load draft model"), TEXT("draft model vocab"), TEXT("draft model bos"), TEXT("draft model eos"),
            TEXT("failed to initialize speculative"), TEXT("speculative decoding not supported"), TEXT("does not match the draft model"), TEXT("requires a DFlash draft model") })
        {
            if (LogText.Contains(Needle, ESearchCase::IgnoreCase))
            {
                return true;
            }
        }
        return false;
    }

    bool LogShowsFitShortfall(const FString& LogText)
    {
        return LogText.Contains(TEXT("cannot meet free memory target"), ESearchCase::IgnoreCase);
    }

    FString PairKey(const FString& MainPath, const FString& DraftPath)
    {
        return FPaths::ConvertRelativePathToFull(MainPath).ToLower() + TEXT("|") + FPaths::ConvertRelativePathToFull(DraftPath).ToLower();
    }

    TMap<FString, FUEAssistDraftRecord> LoadRecords()
    {
        TMap<FString, FUEAssistDraftRecord> Records;
        const TSharedPtr<FJsonObject> Root = LoadDraftStore();
        if (!Root.IsValid())
        {
            return Records;
        }
        for (const auto& Pair : Root->Values)
        {
            FUEAssistDraftRecord Record;
            if (Pair.Value.IsValid() && Pair.Value->Type == EJson::Object && ReadDraftRecord(Pair.Value->AsObject(), Record))
            {
                Records.Add(FString(Pair.Key), Record);
            }
        }
        return Records;
    }

    void MarkFailed(const FString& MainPath, const FString& DraftPath)
    {
        FUEAssistDraftRecord Record = StoredRecord(MainPath, DraftPath);
        Record.bFailed = true;
        SaveDraftRecord(MainPath, DraftPath, Record);
    }

    void RecordAcceptance(const FString& MainPath, const FString& DraftPath, int64 Drafted, int64 Accepted, int32 DraftLength)
    {
        if (Drafted <= 0 || DraftLength <= 0)
        {
            return;
        }
        FUEAssistDraftRecord Record = StoredRecord(MainPath, DraftPath);
        UpdateAcceptance(Record, Drafted, Accepted, DraftLength);
        SaveDraftRecord(MainPath, DraftPath, Record);
    }

    FString GetStorePath()
    {
        return DraftStoreOverride().IsEmpty() ? FPaths::Combine(FPlatformProcess::UserSettingsDir(), TEXT("UEAssist"), TEXT("speculative.json")) : DraftStoreOverride();
    }

    void SetStorePathForTests(const FString& Path)
    {
        DraftStoreOverride() = Path;
    }
}
