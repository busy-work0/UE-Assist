#include "Core/UEAssistGguf.h"
#include "Core/UEAssistSpeculative.h"
#include "Core/UEAssistTuning.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"

#if WITH_DEV_AUTOMATION_TESTS

// Named namespace (not anonymous): the other test files already define FGgufWriter, TestFlags... in unity builds.
namespace UEAssistSpeculativeTests
{
    constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter;
    constexpr int64 GiB = 1024ll * 1024 * 1024;

    // GGUF v3 header of a text model with its tokenizer (token list, BOS/EOS), parsed in memory or saved with zero data.
    struct FTokenizerGguf
    {
        TArray<uint8> Kv;
        TArray<uint8> Infos;
        uint64 KvCount = 0;
        uint64 TensorCount = 0;

        template <typename T> static void Put(TArray<uint8>& Out, T Value) { Out.Append(reinterpret_cast<const uint8*>(&Value), sizeof(T)); }
        static void PutString(TArray<uint8>& Out, const FString& Text)
        {
            const FTCHARToUTF8 Utf8(*Text);
            Put<uint64>(Out, static_cast<uint64>(Utf8.Length()));
            Out.Append(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
        }
        void String(const FString& Key, const FString& Value) { PutString(Kv, Key); Put<uint32>(Kv, 8); PutString(Kv, Value); ++KvCount; }
        void UInt(const FString& Key, uint32 Value) { PutString(Kv, Key); Put<uint32>(Kv, 4); Put<uint32>(Kv, Value); ++KvCount; }
        void Bool(const FString& Key, bool bValue) { PutString(Kv, Key); Put<uint32>(Kv, 7); Put<uint8>(Kv, bValue ? 1 : 0); ++KvCount; }
        void Tokens(const TArray<FString>& Texts)
        {
            PutString(Kv, TEXT("tokenizer.ggml.tokens"));
            Put<uint32>(Kv, 9);
            Put<uint32>(Kv, 8);
            Put<uint64>(Kv, static_cast<uint64>(Texts.Num()));
            for (const FString& Text : Texts)
            {
                PutString(Kv, Text);
            }
            ++KvCount;
        }
        void Tensor(const FString& Name)
        {
            PutString(Infos, Name);
            Put<uint32>(Infos, 1);
            Put<uint64>(Infos, 16);
            Put<uint32>(Infos, 0);
            Put<uint64>(Infos, TensorCount * 64);
            ++TensorCount;
        }
        TArray<uint8> Header() const
        {
            TArray<uint8> Bytes;
            Put<uint32>(Bytes, 0x46554747u);
            Put<uint32>(Bytes, 3);
            Put<uint64>(Bytes, TensorCount);
            Put<uint64>(Bytes, KvCount);
            Bytes.Append(Kv);
            Bytes.Append(Infos);
            return Bytes;
        }
        // Parsed as if the whole file were TotalBytes long (tensor data is never read).
        FUEAssistGgufInfo Parse(int64 TotalBytes) const
        {
            bool bNeedMore = false;
            return UEAssist::Gguf::ParseHeader(Header(), TotalBytes, bNeedMore);
        }
        bool Save(const FString& Path, int32 DataBytes) const
        {
            TArray<uint8> Bytes = Header();
            Bytes.AddZeroed(32 + DataBytes);
            return FFileHelper::SaveArrayToFile(Bytes, *Path);
        }
    };

    struct FModelSpec
    {
        FString Arch = TEXT("qwen2");
        FString SizeLabel;
        uint32 Blocks = 2;
        uint32 KvHeads = 2;
        uint32 HeadDim = 64;
        FString Tokenizer = TEXT("gpt2");
        uint32 Bos = 1;
        uint32 Eos = 2;
        bool bAddBos = false;
    };

    // Count token texts "w0".."wN"; the Changed id (if any) gets another text.
    TArray<FString> MakeVocab(int32 Count, int32 Changed = INDEX_NONE)
    {
        TArray<FString> Texts;
        for (int32 Index = 0; Index < Count; ++Index)
        {
            Texts.Add(Index == Changed ? FString::Printf(TEXT("other%d"), Index) : FString::Printf(TEXT("w%d"), Index));
        }
        return Texts;
    }

    FTokenizerGguf MakeModel(const FModelSpec& Spec, const TArray<FString>& Vocab)
    {
        FTokenizerGguf Writer;
        Writer.String(TEXT("general.architecture"), Spec.Arch);
        if (!Spec.SizeLabel.IsEmpty())
        {
            Writer.String(TEXT("general.size_label"), Spec.SizeLabel);
        }
        Writer.UInt(Spec.Arch + TEXT(".block_count"), Spec.Blocks);
        Writer.UInt(Spec.Arch + TEXT(".context_length"), 32768);
        Writer.UInt(Spec.Arch + TEXT(".attention.head_count"), Spec.KvHeads * 4);
        Writer.UInt(Spec.Arch + TEXT(".attention.head_count_kv"), Spec.KvHeads);
        Writer.UInt(Spec.Arch + TEXT(".attention.key_length"), Spec.HeadDim);
        Writer.UInt(Spec.Arch + TEXT(".attention.value_length"), Spec.HeadDim);
        Writer.String(TEXT("tokenizer.ggml.model"), Spec.Tokenizer);
        Writer.Tokens(Vocab);
        Writer.UInt(TEXT("tokenizer.ggml.bos_token_id"), Spec.Bos);
        Writer.UInt(TEXT("tokenizer.ggml.eos_token_id"), Spec.Eos);
        Writer.Bool(TEXT("tokenizer.ggml.add_bos_token"), Spec.bAddBos);
        Writer.Tensor(TEXT("token_embd.weight"));
        for (uint32 Block = 0; Block < Spec.Blocks; ++Block)
        {
            Writer.Tensor(FString::Printf(TEXT("blk.%u.attn_q.weight"), Block));
        }
        Writer.Tensor(TEXT("output.weight"));
        return Writer;
    }

    // Qwen2.5-14B-like model (48 layers, 8 KV heads of 128) and 0.5B-like draft (24 layers, 2 KV heads of 64).
    FModelSpec MainSpec(const TCHAR* SizeLabel = TEXT("14B"))
    {
        FModelSpec Spec;
        Spec.SizeLabel = SizeLabel;
        Spec.Blocks = 48;
        Spec.KvHeads = 8;
        Spec.HeadDim = 128;
        return Spec;
    }

    FModelSpec DraftSpec(const TCHAR* SizeLabel = TEXT("0.5B"))
    {
        FModelSpec Spec;
        Spec.SizeLabel = SizeLabel;
        Spec.Blocks = 24;
        Spec.KvHeads = 2;
        Spec.HeadDim = 64;
        return Spec;
    }

    FUEAssistTuningInput MakeInput(const FUEAssistGgufInfo& Main, int64 FreeMiB)
    {
        FUEAssistTuningInput Input;
        Input.Model = Main;
        Input.bDevicesProbed = true;
        Input.bHasGpu = true;
        Input.Gpu.FreeMiB = FreeMiB;
        Input.Gpu.TotalMiB = 24576;
        Input.MarginGB = 1.5f;
        Input.PhysicalCores = 8;
        Input.Caps.bIsServer = true;
        Input.Caps.bKvCacheType = true;
        Input.Caps.bFlashAttnValue = true;
        Input.Caps.bFitTarget = true;
        Input.Caps.bSpecDraft = true;
        Input.Caps.bSpecDraftCacheType = true;
        return Input;
    }

    struct FDraftStoreScope
    {
        explicit FDraftStoreScope(const FString& Path) { UEAssist::Speculative::SetStorePathForTests(Path); }
        ~FDraftStoreScope() { UEAssist::Speculative::SetStorePathForTests(FString()); }
    };
}

// The speedup formula, the draft length it picks, and the inversion of the rate llama-server reports.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistSpeculativeMathTest, "UEAssist.Speculative.Math", UEAssistSpeculativeTests::Flags)
bool FUEAssistSpeculativeMathTest::RunTest(const FString& Parameters)
{
    using namespace UEAssist::Speculative;
    TestTrue(TEXT("E(0.6, 3) = (1 - 0.6^4) / 0.4"), FMath::IsNearlyEqual(ExpectedTokensPerStep(0.6, 3), 2.176, 1e-9));
    TestTrue(TEXT("a = 1: every draft token kept, plus one"), FMath::IsNearlyEqual(ExpectedTokensPerStep(1.0, 4), 5.0, 1e-9));
    TestTrue(TEXT("S(0.6, 3, 1/8)"), FMath::IsNearlyEqual(Speedup(0.6, 3, 0.125), 2.176 / 1.375, 1e-9));

    double Gain = 0.0;
    TestEqual(TEXT("c = 0.05 -> g = 4"), BestDraftLength(0.6, 0.05, Gain), 4);
    TestEqual(TEXT("c = 1/8 -> g = 3"), BestDraftLength(0.6, 0.125, Gain), 3);
    TestTrue(TEXT("...x1.58"), FMath::IsNearlyEqual(Gain, 1.5825, 1e-3));
    TestEqual(TEXT("c = 0.25 -> g = 2"), BestDraftLength(0.6, 0.25, Gain), 2);
    TestEqual(TEXT("c = 0.4 -> g = 1"), BestDraftLength(0.6, 0.4, Gain), 1);
    TestEqual(TEXT("High acceptance drafts longer"), BestDraftLength(0.9, 0.05, Gain), 13);
    // The 1/8 ratio: the length chosen at c = 1/8 still gains more than MinSpeedup if the real c is twice as high.
    TestTrue(TEXT("Robust to a factor-2 error on c"), Speedup(0.6, 3, 0.25) >= MinSpeedup);
    BestDraftLength(0.6, 0.65, Gain);
    TestTrue(TEXT("A draft costing more than a slows down"), Gain < 1.0);

    TestTrue(TEXT("g = 1: rate = acceptance"), FMath::IsNearlyEqual(AcceptanceFromRate(0.6, 1), 0.6, 1e-6));
    TestTrue(TEXT("g = 3: rate 0.392 is a = 0.6"), FMath::IsNearlyEqual(AcceptanceFromRate(0.392, 3), 0.6, 1e-6));
    TestTrue(TEXT("All accepted"), AcceptanceFromRate(1.0, 4) > 0.999);
    TestTrue(TEXT("None accepted"), AcceptanceFromRate(0.0, 4) < 0.001);

    // 300 drafted, 195 accepted with g = 3 (a ~ 0.8 over 100 steps), mixed with the prior (0.6 over 32 steps).
    FUEAssistDraftRecord Record;
    UpdateAcceptance(Record, 300, 195, 3);
    TestTrue(TEXT("Posterior between prior and measure"), Record.Acceptance > 0.74 && Record.Acceptance < 0.76);
    TestTrue(TEXT("Weight = prior + steps"), FMath::IsNearlyEqual(Record.Steps, 132.0, 1e-9));
    UpdateAcceptance(Record, 30000, 19500, 3);
    TestTrue(TEXT("Evidence wins"), Record.Acceptance > 0.79 && Record.Acceptance < 0.81);
    TestTrue(TEXT("Weight capped"), FMath::IsNearlyEqual(Record.Steps, MaxSteps, 1e-9));
    UpdateAcceptance(Record, 0, 0, 3);
    TestTrue(TEXT("No draft tokens: unchanged"), FMath::IsNearlyEqual(Record.Steps, MaxSteps, 1e-9));
    return true;
}

// Tokenizer facts read from synthetic headers and compared the way llama.cpp does.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistSpeculativeVocabularyTest, "UEAssist.Speculative.Vocabulary", UEAssistSpeculativeTests::Flags)
bool FUEAssistSpeculativeVocabularyTest::RunTest(const FString& Parameters)
{
    using namespace UEAssistSpeculativeTests;
    using UEAssist::Speculative::SameVocabulary;
    const FUEAssistGgufInfo Main = MakeModel(MainSpec(), MakeVocab(600)).Parse(9 * GiB);
    TestTrue(TEXT("Header still valid"), Main.bValid && Main.BlockCount == 48 && Main.HeadCountKv == 8 && Main.KeyLength == 128);
    TestEqual(TEXT("Vocabulary size"), Main.VocabSize, 600);
    TestEqual(TEXT("Tokenizer model"), Main.TokenizerModel, FString(TEXT("gpt2")));
    TestTrue(TEXT("BOS/EOS read"), Main.BosTokenId == 1 && Main.EosTokenId == 2 && Main.AddBos == 0 && Main.AddEos == -1);
    TestEqual(TEXT("129 prefix hashes"), Main.VocabPrefixHashes.Num(), 129);

    auto Draft = [](int32 Count, int32 Changed = INDEX_NONE, TFunction<void(FModelSpec&)> Edit = nullptr)
    {
        FModelSpec Spec = DraftSpec();
        if (Edit)
        {
            Edit(Spec);
        }
        return MakeModel(Spec, MakeVocab(Count, Changed)).Parse(GiB / 2);
    };
    TestTrue(TEXT("Same tokens, 128 padding tokens fewer (Qwen2.5 0.5B vs 14B)"), SameVocabulary(Main, Draft(472)));
    TestTrue(TEXT("Symmetric"), SameVocabulary(Draft(472), Main));
    TestTrue(TEXT("Same size"), SameVocabulary(Main, Draft(600)));
    TestFalse(TEXT("129 tokens apart: refused"), SameVocabulary(Main, Draft(471)));
    TestFalse(TEXT("One token text differs"), SameVocabulary(Main, Draft(600, 300)));
    TestTrue(TEXT("Ids under 5 are not compared"), SameVocabulary(Main, Draft(600, 2)));
    TestFalse(TEXT("Other tokenizer type"), SameVocabulary(Main, Draft(600, INDEX_NONE, [](FModelSpec& Spec) { Spec.Tokenizer = TEXT("llama"); })));
    TestFalse(TEXT("Other EOS"), SameVocabulary(Main, Draft(600, INDEX_NONE, [](FModelSpec& Spec) { Spec.Eos = 3; })));
    TestTrue(TEXT("Other BOS, never added"), SameVocabulary(Main, Draft(600, INDEX_NONE, [](FModelSpec& Spec) { Spec.Bos = 7; })));
    TestFalse(TEXT("BOS added by one model only"), SameVocabulary(Main, Draft(600, INDEX_NONE, [](FModelSpec& Spec) { Spec.bAddBos = true; })));

    FModelSpec Llama = MainSpec(TEXT("8B"));
    Llama.Tokenizer = TEXT("llama");
    Llama.bAddBos = true;
    const FUEAssistGgufInfo LlamaMain = MakeModel(Llama, MakeVocab(600)).Parse(5 * GiB);
    TestFalse(TEXT("BOS added by both, other id"), SameVocabulary(LlamaMain, Draft(600, INDEX_NONE, [](FModelSpec& Spec) { Spec.Tokenizer = TEXT("llama"); Spec.bAddBos = true; Spec.Bos = 7; })));
    TestTrue(TEXT("BOS added by both, same id"), SameVocabulary(LlamaMain, Draft(600, INDEX_NONE, [](FModelSpec& Spec) { Spec.Tokenizer = TEXT("llama"); Spec.bAddBos = true; })));

    FUEAssistGgufInfo NoTokens;
    NoTokens.bValid = true;
    TestFalse(TEXT("No tokenizer: never a draft"), SameVocabulary(Main, NoTokens));

    TArray<uint8> Truncated = MakeModel(MainSpec(), MakeVocab(600)).Header();
    Truncated.SetNum(Truncated.Num() / 2);
    bool bNeedMore = false;
    UEAssist::Gguf::ParseHeader(Truncated, 9 * GiB, bNeedMore);
    TestTrue(TEXT("Header cut inside the token list asks for more data"), bNeedMore);
    return true;
}

// The decision: gates, compatibility, 1/8 rule, learned acceptance and the memory rule (the model never loses a layer).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistSpeculativePlanTest, "UEAssist.Speculative.Plan", UEAssistSpeculativeTests::Flags)
bool FUEAssistSpeculativePlanTest::RunTest(const FString& Parameters)
{
    using namespace UEAssistSpeculativeTests;
    using namespace UEAssist::Speculative;
    const FString MainPath = TEXT("D:/Models/Qwen2.5-14B-Instruct-Q4_K_M.gguf");
    const FString DraftPath = TEXT("D:/Models/Qwen2.5-0.5B-Instruct-Q8_0.gguf");
    const FUEAssistGgufInfo Main = MakeModel(MainSpec(), MakeVocab(600)).Parse(static_cast<int64>(8.5 * GiB));
    TArray<FUEAssistDraftCandidate> Candidates;
    Candidates.Add({ DraftPath, MakeModel(DraftSpec(), MakeVocab(472)).Parse(static_cast<int64>(0.53 * GiB)) });
    // 2B for 14B: 1/7 of the parameters, over the 1/8 limit.
    Candidates.Add({ TEXT("D:/Models/Qwen2.5-2B-Q4.gguf"), MakeModel(DraftSpec(TEXT("2B")), MakeVocab(472)).Parse(static_cast<int64>(1.2 * GiB)) });
    int32 Searches = 0;
    auto Find = [&Candidates, &Searches]() { ++Searches; return Candidates; };
    const TMap<FString, FUEAssistDraftRecord> NoRecords;

    // 16 GB free: 14B Q4 (8.5 GiB + 816 MiB of q8_0 KV) and the 0.5B draft (723 MiB) both fit.
    FUEAssistTuningInput Input = MakeInput(Main, 16000);
    FUEAssistDraftPlan Plan = UEAssist::Speculative::Plan(Input, MainPath, false, Find, NoRecords);
    AddInfo(Plan.Reason);
    TestTrue(TEXT("Draft chosen"), Plan.IsEnabled() && Plan.DraftPath == DraftPath);
    TestEqual(TEXT("c = 0.118, a = 0.6 -> 3 tokens per step"), Plan.DraftMax, 3);
    TestTrue(TEXT("Expected x1.61"), FMath::IsNearlyEqual(Plan.Speedup, 1.608, 1e-2));
    TestTrue(TEXT("Weights + q8_0 KV + buffers reserved"), Plan.GpuMiB >= 715 && Plan.GpuMiB <= 730);
    TestTrue(TEXT("Reason shown"), Plan.Reason.Contains(TEXT("x1.61")) && Plan.Reason.Contains(TEXT("supposée")));

    // The model fits alone but not with the draft: no draft, the model keeps every layer.
    Plan = UEAssist::Speculative::Plan(MakeInput(Main, 11900), MainPath, false, Find, NoRecords);
    TestFalse(TEXT("No room next to the whole model"), Plan.IsEnabled());
    TestTrue(TEXT("...and why"), Plan.Reason.Contains(TEXT("VRAM")));

    // Cheap gates first: no file is read when a draft cannot be used.
    Searches = 0;
    TestFalse(TEXT("Model already partly off the GPU"), UEAssist::Speculative::Plan(MakeInput(Main, 10200), MainPath, false, Find, NoRecords).IsEnabled());
    TestFalse(TEXT("Projector loaded"), UEAssist::Speculative::Plan(Input, MainPath, true, Find, NoRecords).IsEnabled());
    FUEAssistTuningInput OldServer = Input;
    OldServer.Caps.bSpecDraft = false;
    TestFalse(TEXT("llama-server without --spec-draft-model"), UEAssist::Speculative::Plan(OldServer, MainPath, false, Find, NoRecords).IsEnabled());
    FUEAssistTuningInput Fallback = Input;
    Fallback.FallbackLevel = 1;
    TestFalse(TEXT("Out-of-memory fallback"), UEAssist::Speculative::Plan(Fallback, MainPath, false, Find, NoRecords).IsEnabled());
    FUEAssistTuningInput Manual = Input;
    Manual.GpuLayersOverride = 40;
    TestFalse(TEXT("Manual GPU layers"), UEAssist::Speculative::Plan(Manual, MainPath, false, Find, NoRecords).IsEnabled());
    TestEqual(TEXT("No search for any of them"), Searches, 0);

    // What this PC learned about the pair.
    TMap<FString, FUEAssistDraftRecord> Records;
    FUEAssistDraftRecord Learned;
    Learned.MainSize = Main.FileSize;
    Learned.DraftSize = Candidates[0].Info.FileSize;
    Learned.bFailed = true;
    Records.Add(PairKey(MainPath, DraftPath), Learned);
    Plan = UEAssist::Speculative::Plan(Input, MainPath, false, Find, Records);
    TestTrue(TEXT("Refused before: not tried again, nothing else qualifies"), !Plan.IsEnabled() && Plan.Reason.IsEmpty());
    Records[PairKey(MainPath, DraftPath)].DraftSize += 1;
    TestTrue(TEXT("Another file at that path: tried again"), UEAssist::Speculative::Plan(Input, MainPath, false, Find, Records).IsEnabled());

    Learned.DraftSize = Candidates[0].Info.FileSize;
    Learned.bFailed = false;
    Learned.Steps = 500.0;
    Learned.Acceptance = 0.85;
    Records.Add(PairKey(MainPath, DraftPath), Learned);
    Plan = UEAssist::Speculative::Plan(Input, MainPath, false, Find, Records);
    TestEqual(TEXT("Measured a = 0.85 -> 7 tokens per step"), Plan.DraftMax, 7);
    TestTrue(TEXT("Measured acceptance named"), Plan.Reason.Contains(TEXT("mesurée")));
    Learned.Acceptance = 0.2;
    Records.Add(PairKey(MainPath, DraftPath), Learned);
    Plan = UEAssist::Speculative::Plan(Input, MainPath, false, Find, Records);
    TestTrue(TEXT("Measured a = 0.2: x1.07, not worth it"), !Plan.IsEnabled() && Plan.Reason.Contains(TEXT("inutile")));

    // A 4B model is already fast: a 0.5B draft costs c = 0.4 of it, x1.14 at best.
    const FUEAssistGgufInfo Small = MakeModel(MainSpec(TEXT("4B")), MakeVocab(600)).Parse(static_cast<int64>(2.5 * GiB));
    Plan = UEAssist::Speculative::Plan(MakeInput(Small, 16000), TEXT("D:/Models/Qwen2.5-4B.gguf"), false, Find, NoRecords);
    TestTrue(TEXT("Small model: no gain"), !Plan.IsEnabled() && Plan.Reason.Contains(TEXT("inutile")));

    // Another vocabulary: silently ignored.
    TArray<FUEAssistDraftCandidate> Foreign;
    Foreign.Add({ DraftPath, MakeModel(DraftSpec(), MakeVocab(472, 300)).Parse(static_cast<int64>(0.53 * GiB)) });
    Plan = UEAssist::Speculative::Plan(Input, MainPath, false, [&Foreign]() { return Foreign; }, NoRecords);
    TestTrue(TEXT("Incompatible draft ignored"), !Plan.IsEnabled() && Plan.Reason.IsEmpty());

    // The reservation lowers the layer estimate; the --fit margin stays the Unreal margin (llama.cpp measures the
    // draft and the projector itself: adding them would reserve their VRAM twice).
    FUEAssistTuningInput WithDraft = Input;
    WithDraft.DraftGpuMiB = 723;
    WithDraft.ExtraGpuMiB = 900;
    TestEqual(TEXT("Fit margin without draft"), UEAssist::Tuning::Compute(Input).FitTargetMiB, 1536);
    TestEqual(TEXT("Fit margin with draft and projector: not counted twice"), UEAssist::Tuning::Compute(WithDraft).FitTargetMiB, 1536);
    return true;
}

// Options of llama-server b12810, exact arguments, and the log lines that decide a retry.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistSpeculativeArgumentsTest, "UEAssist.Speculative.ServerArguments", UEAssistSpeculativeTests::Flags)
bool FUEAssistSpeculativeArgumentsTest::RunTest(const FString& Parameters)
{
    const FString Help = TEXT(
        "--host HOST                             ip address to listen\n"
        "--port PORT                             port to listen\n"
        "--spec-draft-type-k, -ctkd, --cache-type-k-draft TYPE\n"
        "                                        KV cache data type for K for the draft model\n"
        "--spec-draft-type-v, -ctvd, --cache-type-v-draft TYPE\n"
        "--spec-draft-n-max N                    number of tokens to draft for speculative decoding (default: 3)\n"
        "--spec-draft-ngl, -ngld, --gpu-layers-draft, --n-gpu-layers-draft N\n"
        "--spec-draft-model, -md, --model-draft FNAME\n"
        "--draft, --draft-n, --draft-max N       the argument has been removed. use --spec-draft-n-max or\n");
    FUEAssistServerCaps Caps = UEAssist::Tuning::ParseHelp(Help);
    TestTrue(TEXT("Draft options found"), Caps.bSpecDraft);
    TestTrue(TEXT("Draft KV type found"), Caps.bSpecDraftCacheType);
    const FString OldHelp = TEXT("--host H\n--port P\n-md,   --model-draft FNAME  draft model\n--draft-max, --draft, --draft-n N  tokens to draft (default: 16)\n-ngld, --gpu-layers-draft N\n");
    TestFalse(TEXT("Older option names: not used"), UEAssist::Tuning::ParseHelp(OldHelp).bSpecDraft);

    FUEAssistTuning Tuning;
    Tuning.ContextSize = 8192;
    Tuning.Threads = 6;
    Tuning.KvCacheType = TEXT("q8_0");
    const FString Model = TEXT("D:/m/main.gguf");
    const FString Draft = TEXT("D:/m/draft.gguf");
    FString Args = UEAssist::Tuning::BuildServerArguments(Tuning, Caps, Model, 8089, FString(), true, FString(), FString(), Draft, 3);
    TestTrue(TEXT("Draft model, all layers on the GPU, 3 tokens"), Args.Contains(TEXT("--spec-draft-model \"D:/m/draft.gguf\" --spec-draft-ngl 999 --spec-draft-n-max 3")));
    TestTrue(TEXT("Draft KV cache like the model's"), Args.Contains(TEXT("--spec-draft-type-k q8_0 --spec-draft-type-v q8_0")));
    TestFalse(TEXT("Removed option never passed"), Args.Contains(TEXT("--draft-max")));
    TestFalse(TEXT("Type left to llama.cpp's detection"), Args.Contains(TEXT("--spec-type")));
    Tuning.KvCacheType = TEXT("f16");
    TestFalse(TEXT("f16 KV: default draft KV"), UEAssist::Tuning::BuildServerArguments(Tuning, Caps, Model, 8089, FString(), true, FString(), FString(), Draft, 3).Contains(TEXT("--spec-draft-type-k")));
    TestEqual(TEXT("No draft: same line as before"),
        UEAssist::Tuning::BuildServerArguments(Tuning, Caps, Model, 8089, FString(), true, FString(), FString(), FString(), 0),
        UEAssist::Tuning::BuildServerArguments(Tuning, Caps, Model, 8089, FString(), true));
    Caps.bSpecDraft = false;
    TestFalse(TEXT("Server without the options: nothing passed"), UEAssist::Tuning::BuildServerArguments(Tuning, Caps, Model, 8089, FString(), true, FString(), FString(), Draft, 3).Contains(TEXT("--spec-draft")));

    using namespace UEAssist::Speculative;
    TestTrue(TEXT("Draft refused (vocabulary)"), LogBlamesDraft(TEXT("spec: draft model vocab must match target model to use speculation but token 151665 content differs")));
    TestTrue(TEXT("Draft refused (load)"), LogBlamesDraft(TEXT("srv  load_model: failed to load draft model, 'D:/m/draft.gguf'")));
    TestFalse(TEXT("Normal speculative log"), LogBlamesDraft(TEXT("srv  load_model: speculative decoding context initialized")));
    TestTrue(TEXT("--fit took memory back"), LogShowsFitShortfall(TEXT("common_fit_params: cannot meet free memory target of 2259 MiB, need to reduce device memory by 300 MiB")));
    TestFalse(TEXT("--fit satisfied"), LogShowsFitShortfall(TEXT("common_fit_params: targets for free memory can be met on all devices, no changes needed")));
    return true;
}

// Real files: which neighbours are read as candidates, and the per-pair memory kept on this PC.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistSpeculativeFilesTest, "UEAssist.Speculative.CandidatesAndMemory", UEAssistSpeculativeTests::Flags)
bool FUEAssistSpeculativeFilesTest::RunTest(const FString& Parameters)
{
    using namespace UEAssistSpeculativeTests;
    const FString Folder = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("UEAssistTests"), FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    const FString MainPath = FPaths::Combine(Folder, TEXT("Qwen2.5-14B-Instruct-Q4_K_M.gguf"));
    const FString DraftPath = FPaths::Combine(Folder, TEXT("Qwen2.5-0.5B-Instruct-Q8_0.gguf"));
    const FString OtherPath = FPaths::Combine(Folder, TEXT("Elsewhere"), TEXT("Qwen2.5-1.5B-Instruct-Q4_K_M.gguf"));
    TestTrue(TEXT("Model written"), MakeModel(MainSpec(), MakeVocab(600)).Save(MainPath, 64 * 1024));
    TestTrue(TEXT("Draft written"), MakeModel(DraftSpec(), MakeVocab(472)).Save(DraftPath, 1024));
    TestTrue(TEXT("Recent model written"), MakeModel(DraftSpec(TEXT("1.5B")), MakeVocab(472)).Save(OtherPath, 1024));
    TestTrue(TEXT("Projector written"), MakeModel(DraftSpec(), MakeVocab(472)).Save(FPaths::Combine(Folder, TEXT("mmproj-Qwen2.5-14B-f16.gguf")), 1024));
    TestTrue(TEXT("Split part written"), MakeModel(DraftSpec(), MakeVocab(472)).Save(FPaths::Combine(Folder, TEXT("Big-00001-of-00002.gguf")), 1024));
    TestTrue(TEXT("Large neighbour written"), MakeModel(MainSpec(TEXT("7B")), MakeVocab(600)).Save(FPaths::Combine(Folder, TEXT("Qwen2.5-7B-Instruct-Q4_K_M.gguf")), 32 * 1024));

    const int64 MainSize = IFileManager::Get().FileSize(*MainPath);
    const TArray<FString> Recent = { OtherPath, TEXT("Z:/UE_ASSIST_absent/missing.gguf"), FPaths::Combine(Folder, TEXT("notes.txt")), MainPath };
    const TArray<FUEAssistDraftCandidate> Found = UEAssist::Speculative::FindCandidates(MainPath, MainSize, Recent);
    TArray<FString> Names;
    for (const FUEAssistDraftCandidate& Candidate : Found)
    {
        Names.Add(FPaths::GetCleanFilename(Candidate.Path));
    }
    AddInfo(FString::Join(Names, TEXT(", ")));
    TestEqual(TEXT("Two candidates"), Names.Num(), 2);
    TestTrue(TEXT("Draft of the folder"), Names.Contains(TEXT("Qwen2.5-0.5B-Instruct-Q8_0.gguf")));
    TestTrue(TEXT("Draft of the recent list"), Names.Contains(TEXT("Qwen2.5-1.5B-Instruct-Q4_K_M.gguf")));
    TestTrue(TEXT("Tokenizer read"), Found.Num() > 0 && Found[0].Info.VocabSize == 472);
    TestTrue(TEXT("Split model part never a draft"), UEAssist::Speculative::FindCandidates(FPaths::Combine(Folder, TEXT("Big-00001-of-00002.gguf")), MainSize, Recent).IsEmpty());

    {
        const FDraftStoreScope Scope(FPaths::Combine(Folder, TEXT("speculative.json")));
        UEAssist::Speculative::MarkFailed(MainPath, DraftPath);
        UEAssist::Speculative::RecordAcceptance(MainPath, DraftPath, 300, 195, 3);
        TMap<FString, FUEAssistDraftRecord> Records = UEAssist::Speculative::LoadRecords();
        const FUEAssistDraftRecord* Record = Records.Find(UEAssist::Speculative::PairKey(MainPath, DraftPath));
        TestTrue(TEXT("Refusal and acceptance stored"), Record && Record->bFailed && Record->Acceptance > 0.74 && Record->Acceptance < 0.76
            && Record->MainSize == MainSize && Record->DraftSize == IFileManager::Get().FileSize(*DraftPath));

        // Another file at the draft path: what was learned no longer applies.
        TestTrue(TEXT("Draft replaced"), MakeModel(DraftSpec(), MakeVocab(472)).Save(DraftPath, 2048));
        UEAssist::Speculative::RecordAcceptance(MainPath, DraftPath, 300, 195, 3);
        Records = UEAssist::Speculative::LoadRecords();
        Record = Records.Find(UEAssist::Speculative::PairKey(MainPath, DraftPath));
        TestTrue(TEXT("Fresh record for the new file"), Record && !Record->bFailed && FMath::IsNearlyEqual(Record->Steps, 132.0, 1e-6));
    }

    IFileManager::Get().DeleteDirectory(*Folder, false, true);
    return true;
}

#endif
