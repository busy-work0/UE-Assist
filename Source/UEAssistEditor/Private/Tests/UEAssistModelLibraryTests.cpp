#include "AI/LocalLlamaServer.h"
#include "AI/ProviderRegistry.h"
#include "AI/UEAssistModelCalibrator.h"
#include "Core/UEAssistGguf.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Runtime/UEAssistResourceGovernor.h"
#include "Tests/AutomationCommon.h"
#include "Core/UEAssistModelLibrary.h"
#include "Core/UEAssistModelProfile.h"
#include "Core/UEAssistJson.h"
#include "Core/UEAssistReliability.h"
#include "Runtime/UEAssistConfirm.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "UEAssistSettings.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
    constexpr EAutomationTestFlags LibraryTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter;

    FString TempFolder()
    {
        return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("UEAssistTests"), FGuid::NewGuid().ToString(EGuidFormats::Digits));
    }

    // Minimal safetensors file: 8-byte little-endian header length, JSON header, then 2 bytes of data per tensor.
    bool WriteSafetensors(const FString& Path, const TArray<FString>& Names)
    {
        FString Header = TEXT("{\"__metadata__\":{\"format\":\"pt\"}");
        for (int32 Index = 0; Index < Names.Num(); ++Index)
        {
            Header += FString::Printf(TEXT(",\"%s\":{\"dtype\":\"F16\",\"shape\":[1],\"data_offsets\":[%d,%d]}"), *Names[Index], Index * 2, Index * 2 + 2);
        }
        Header += TEXT("}");
        const FTCHARToUTF8 Utf8(*Header);
        TArray<uint8> Bytes;
        const uint64 Length = static_cast<uint64>(Utf8.Length());
        Bytes.Append(reinterpret_cast<const uint8*>(&Length), sizeof(Length));
        Bytes.Append(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
        Bytes.AddZeroed(Names.Num() * 2);
        return FFileHelper::SaveArrayToFile(Bytes, *Path);
    }

    // Minimal GGUF v3 file: string and uint32 metadata, tensor infos, aligned data.
    struct FGgufWriter
    {
        TArray<uint8> Kv;
        TArray<uint8> Infos;
        uint64 KvCount = 0;
        uint64 TensorCount = 0;

        template <typename T> static void Put(TArray<uint8>& Out, T Value) { Out.Append(reinterpret_cast<const uint8*>(&Value), sizeof(T)); }
        static void PutString(TArray<uint8>& Out, const FString& Text)
        {
            const FTCHARToUTF8 Utf8(*Text);
            Put<uint64>(Out, Utf8.Length());
            Out.Append(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
        }
        void String(const FString& Key, const FString& Value) { PutString(Kv, Key); Put<uint32>(Kv, 8); PutString(Kv, Value); ++KvCount; }
        void UInt(const FString& Key, uint32 Value) { PutString(Kv, Key); Put<uint32>(Kv, 4); Put<uint32>(Kv, Value); ++KvCount; }
        void Tensor(const FString& Name)
        {
            PutString(Infos, Name);
            Put<uint32>(Infos, 1);
            Put<uint64>(Infos, 16);
            Put<uint32>(Infos, 0);
            Put<uint64>(Infos, TensorCount * 64);
            ++TensorCount;
        }
        bool Save(const FString& Path) const
        {
            TArray<uint8> Bytes;
            Put<uint32>(Bytes, 0x46554747u);
            Put<uint32>(Bytes, 3);
            Put<uint64>(Bytes, TensorCount);
            Put<uint64>(Bytes, KvCount);
            Bytes.Append(Kv);
            Bytes.Append(Infos);
            Bytes.AddZeroed(32 + static_cast<int32>(TensorCount) * 64);
            return FFileHelper::SaveArrayToFile(Bytes, *Path);
        }
    };

    struct FStorePathScope
    {
        explicit FStorePathScope(const FString& Path) { UEAssist::ModelProfiles::SetStorePathForTests(Path); }
        ~FStorePathScope() { UEAssist::ModelProfiles::SetStorePathForTests(FString()); }
    };

    // Answers the three calibration probes like a reliable model, synchronously (no server, no model).
    class FCannedProbeProvider final : public IUEAssistProvider
    {
    public:
        virtual FString GetProviderId() const override { return TEXT("test-canned"); }
        virtual FString GetDisplayName() const override { return TEXT("Test"); }
        virtual bool IsOnline() const override { return false; }
        virtual bool IsConfigured(FString& OutReason) const override { return true; }
        virtual void ExecuteAsync(const FUEAssistRequest& Request, FUEAssistChunkCallback OnChunk, FUEAssistCompletionCallback OnComplete) override
        {
            FUEAssistResponse Response;
            Response.bSuccess = true;
            Response.TokensPerSecond = 20.0;
            if (Request.RequestId.EndsWith(TEXT("-0")))
            {
                Response.Text = TEXT("{\"thought\":\"t\",\"action\":{\"tool\":\"list_actors\",\"args\":{\"filter\":\"DirectionalLight\"}}}");
            }
            else if (Request.RequestId.EndsWith(TEXT("-1")))
            {
                Response.Text = TEXT("{\"thought\":\"t\",\"action\":{\"tool\":\"set_property\",\"args\":{\"actor\":\"Sun\",\"property\":\"LightComponent.Intensity\",\"value\":\"8\"}}}");
            }
            else
            {
                Response.Text = TEXT("{\"thought\":\"t\",\"action\":{\"tool\":\"final_answer\",\"args\":{\"answer\":\"Hello!\"}}}");
            }
            OnComplete(Response);
        }
        virtual void Cancel() override {}
    };
}

// Tensor roots: namespaced prefixes keep two segments, the others one.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistTensorRootTest, "UEAssist.ModelLibrary.TensorRoot", LibraryTestFlags)
bool FUEAssistTensorRootTest::RunTest(const FString& Parameters)
{
    using UEAssist::Gguf::TensorRoot;
    TestEqual(TEXT("Text block"), TensorRoot(TEXT("blk.0.attn_q.weight")), FString(TEXT("blk")));
    TestEqual(TEXT("Vision block"), TensorRoot(TEXT("v.blk.3.ffn_up.weight")), FString(TEXT("v.blk")));
    TestEqual(TEXT("Projector"), TensorRoot(TEXT("mm.0.weight")), FString(TEXT("mm.0")));
    TestEqual(TEXT("SD UNet"), TensorRoot(TEXT("model.diffusion_model.input_blocks.0.0.weight")), FString(TEXT("model.diffusion_model")));
    TestEqual(TEXT("LLM layers"), TensorRoot(TEXT("model.layers.0.mlp.up_proj.weight")), FString(TEXT("model.layers")));
    TestEqual(TEXT("SDXL conditioner"), TensorRoot(TEXT("conditioner.embedders.0.transformer.text_model.x")), FString(TEXT("conditioner.embedders")));
    TestEqual(TEXT("Single segment"), TensorRoot(TEXT("output.weight")), FString(TEXT("output")));
    return true;
}

// Classification by content: every family found in real model folders, whatever the file name.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistClassifyTest, "UEAssist.ModelLibrary.Classify", LibraryTestFlags)
bool FUEAssistClassifyTest::RunTest(const FString& Parameters)
{
    using namespace UEAssist::ModelLibrary;
    const FString Folder = TempFolder();
    struct FCase { const TCHAR* File; TArray<FString> Names; EUEAssistModelFileKind Kind; bool bSdxl; };
    const TArray<FCase> Cases = {
        { TEXT("a.safetensors"), { TEXT("model.diffusion_model.input_blocks.0.0.weight"), TEXT("first_stage_model.decoder.conv_in.weight"), TEXT("cond_stage_model.transformer.text_model.embeddings.x") }, EUEAssistModelFileKind::ImageCheckpoint, false },
        { TEXT("b.safetensors"), { TEXT("model.diffusion_model.input_blocks.0.0.weight"), TEXT("first_stage_model.decoder.conv_in.weight"), TEXT("conditioner.embedders.0.transformer.x"),
            TEXT("conditioner.embedders.1.model.transformer.resblocks.0.attn.in_proj_weight"), TEXT("model.diffusion_model.output_blocks.0.0.weight") }, EUEAssistModelFileKind::ImageCheckpoint, true },
        { TEXT("c.safetensors"), { TEXT("double_blocks.0.img_attn.qkv.weight"), TEXT("single_blocks.0.linear1.weight"), TEXT("img_in.weight") }, EUEAssistModelFileKind::DiffusionModel, false },
        { TEXT("d.safetensors"), { TEXT("decoder.conv_in.weight"), TEXT("encoder.conv_in.weight") }, EUEAssistModelFileKind::Vae, false },
        { TEXT("e.safetensors"), { TEXT("text_model.encoder.layers.0.mlp.fc1.weight"), TEXT("text_projection.weight") }, EUEAssistModelFileKind::ClipTextEncoder, false },
        { TEXT("f.safetensors"), { TEXT("encoder.block.0.layer.0.SelfAttention.q.weight"), TEXT("shared.weight") }, EUEAssistModelFileKind::T5TextEncoder, false },
        { TEXT("g.safetensors"), { TEXT("model.layers.0.mlp.up_proj.weight"), TEXT("model.embed_tokens.weight"), TEXT("lm_head.weight") }, EUEAssistModelFileKind::LlmTextEncoder, false },
        { TEXT("h.safetensors"), { TEXT("something.else.weight") }, EUEAssistModelFileKind::Unknown, false },
    };
    for (const FCase& Case : Cases)
    {
        const FString Path = FPaths::Combine(Folder, Case.File);
        TestTrue(FString::Printf(TEXT("Write %s"), Case.File), WriteSafetensors(Path, Case.Names));
        TArray<FString> Names;
        TestTrue(FString::Printf(TEXT("Header of %s"), Case.File), ReadSafetensorsNames(Path, Names) && Names.Num() == Case.Names.Num());
        const FUEAssistModelFile File = ClassifyFile(Path);
        TestEqual(FString::Printf(TEXT("Kind of %s"), Case.File), FString(KindLabel(File.Kind)), FString(KindLabel(Case.Kind)));
        TestEqual(FString::Printf(TEXT("SDXL flag of %s"), Case.File), File.bSdxl, Case.bSdxl);
    }

    // Broken files: no crash, unknown.
    const FString Broken = FPaths::Combine(Folder, TEXT("broken.safetensors"));
    TArray<uint8> Junk = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x7F, '{' };
    FFileHelper::SaveArrayToFile(Junk, *Broken);
    TArray<FString> Names;
    TestFalse(TEXT("Oversized header refused"), ReadSafetensorsNames(Broken, Names));
    TestTrue(TEXT("Broken file unknown"), ClassifyFile(Broken).Kind == EUEAssistModelFileKind::Unknown);

    // GGUF: text model (architecture + layers) and vision projector.
    FGgufWriter Text;
    Text.String(TEXT("general.architecture"), TEXT("llama"));
    Text.UInt(TEXT("llama.block_count"), 2);
    Text.String(TEXT("tokenizer.chat_template"), TEXT("{% if enable_thinking %}<think>{% endif %}"));
    Text.Tensor(TEXT("token_embd.weight"));
    Text.Tensor(TEXT("blk.0.attn_q.weight"));
    Text.Tensor(TEXT("blk.1.attn_q.weight"));
    const FString TextPath = FPaths::Combine(Folder, TEXT("Model-Q4_K_M.gguf"));
    TestTrue(TEXT("Write text GGUF"), Text.Save(TextPath));
    const FUEAssistGgufInfo Info = UEAssist::Gguf::ReadInfo(TextPath);
    TestTrue(TEXT("Roots read"), Info.TensorRoots.Contains(TEXT("blk")) && Info.TensorRoots.Contains(TEXT("token_embd")));
    TestTrue(TEXT("Thinking template"), Info.bChatTemplate && Info.bThinking);
    TestTrue(TEXT("Text model"), ClassifyFile(TextPath).Kind == EUEAssistModelFileKind::TextModel);

    FGgufWriter Projector;
    Projector.String(TEXT("general.architecture"), TEXT("clip"));
    Projector.Tensor(TEXT("v.blk.0.attn_q.weight"));
    Projector.Tensor(TEXT("mm.0.weight"));
    const FString ProjectorPath = FPaths::Combine(Folder, TEXT("mmproj-Model-f16.gguf"));
    TestTrue(TEXT("Write projector GGUF"), Projector.Save(ProjectorPath));
    TestTrue(TEXT("Projector"), ClassifyFile(ProjectorPath).Kind == EUEAssistModelFileKind::VisionProjector);

    // The whole folder: text model with its projector; checkpoint preferred over loose diffusion parts.
    const FUEAssistModelImport Import = ScanFolder(Folder);
    TestEqual(TEXT("One text model"), Import.TextModels.Num(), 1);
    TestTrue(TEXT("Projector paired"), Import.TextModels.Num() == 1 && FPaths::GetCleanFilename(Import.TextModels[0].Projector) == TEXT("mmproj-Model-f16.gguf"));
    TestEqual(TEXT("Largest checkpoint"), FPaths::GetCleanFilename(Import.ImageCheckpoint), FString(TEXT("b.safetensors")));
    TestTrue(TEXT("SDXL"), Import.bSdxl);
    TestTrue(TEXT("Unknown files listed"), Import.Unknown.Num() == 2);
    TestTrue(TEXT("Summary"), Import.Describe().Contains(TEXT("+ vision")) && Import.Describe().Contains(TEXT("SDXL")));

    IFileManager::Get().DeleteDirectory(*Folder, false, true);
    return true;
}

// Grouping and applying: Flux parts end in the advanced image fields, with distilled-model defaults.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistImportApplyTest, "UEAssist.ModelLibrary.GroupAndApply", LibraryTestFlags)
bool FUEAssistImportApplyTest::RunTest(const FString& Parameters)
{
    using namespace UEAssist::ModelLibrary;
    auto Make = [](const TCHAR* Path, EUEAssistModelFileKind Kind, int64 Bytes)
    {
        FUEAssistModelFile File;
        File.Path = Path;
        File.Kind = Kind;
        File.Bytes = Bytes;
        return File;
    };
    const TArray<FUEAssistModelFile> Files = {
        Make(TEXT("C:/M/flux1-schnell-Q4.gguf"), EUEAssistModelFileKind::DiffusionModel, 6000),
        Make(TEXT("C:/M/flux1-schnell-Q2.gguf"), EUEAssistModelFileKind::DiffusionModel, 3000),
        Make(TEXT("C:/M/ae.safetensors"), EUEAssistModelFileKind::Vae, 300),
        Make(TEXT("C:/M/clip_l.safetensors"), EUEAssistModelFileKind::ClipTextEncoder, 200),
        Make(TEXT("C:/M/t5xxl_fp8.safetensors"), EUEAssistModelFileKind::T5TextEncoder, 5000),
        Make(TEXT("C:/M/Text/Chat-9B.gguf"), EUEAssistModelFileKind::TextModel, 5000),
        Make(TEXT("C:/M/Other/mmproj-x.gguf"), EUEAssistModelFileKind::VisionProjector, 800),
    };
    const FUEAssistModelImport Import = Group(Files);
    TestEqual(TEXT("Largest diffusion model"), Import.DiffusionModel, FString(TEXT("C:/M/flux1-schnell-Q4.gguf")));
    TestTrue(TEXT("Components"), Import.Vae.EndsWith(TEXT("ae.safetensors")) && Import.ClipL.EndsWith(TEXT("clip_l.safetensors")) && Import.T5.EndsWith(TEXT("t5xxl_fp8.safetensors")));
    TestTrue(TEXT("Projector of another folder not paired"), Import.TextModels.Num() == 1 && Import.TextModels[0].Projector.IsEmpty());

    UUEAssistSettings* Settings = NewObject<UUEAssistSettings>();
    Settings->MainModelPath.FilePath = TEXT("Z:/missing/model.gguf");
    Settings->ImageModelPath.FilePath = TEXT("C:/old/sd.safetensors");
    Apply(Import, *Settings);
    TestEqual(TEXT("Main model replaced (old one missing)"), Settings->MainModelPath.FilePath, FString(TEXT("C:/M/Text/Chat-9B.gguf")));
    TestTrue(TEXT("Remembered"), Settings->RecentModelPaths.Num() > 0 && Settings->RecentModelPaths[0].EndsWith(TEXT("Chat-9B.gguf")));
    TestTrue(TEXT("Old checkpoint cleared"), Settings->ImageModelPath.FilePath.IsEmpty());
    TestTrue(TEXT("Flux fields"), Settings->ImageDiffusionModelPath.FilePath == Import.DiffusionModel && Settings->ImageT5Path.FilePath == Import.T5);
    TestTrue(TEXT("Schnell: 1024 px, 4 steps, CFG 1"), Settings->ImageWidth == 1024 && Settings->ImageSteps == 4 && FMath::IsNearlyEqual(Settings->ImageCfgScale, 1.0f));

    FUEAssistModelImport Turbo;
    Turbo.ImageCheckpoint = TEXT("C:/M/sd_turbo.safetensors");
    Apply(Turbo, *Settings);
    TestTrue(TEXT("SD-Turbo: 512 px, 4 steps, CFG 1"), Settings->ImageWidth == 512 && Settings->ImageSteps == 4 && FMath::IsNearlyEqual(Settings->ImageCfgScale, 1.0f));
    TestTrue(TEXT("Flux fields cleared"), Settings->ImageDiffusionModelPath.FilePath.IsEmpty() && Settings->ImageT5Path.FilePath.IsEmpty());
    TestEqual(TEXT("Main model kept when no text model"), Settings->MainModelPath.FilePath, FString(TEXT("C:/M/Text/Chat-9B.gguf")));
    return true;
}

// Profiles: Laplace reliability, size classes, store round trip keyed on path and size.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistModelProfileTest, "UEAssist.ModelLibrary.Profiles", LibraryTestFlags)
bool FUEAssistModelProfileTest::RunTest(const FString& Parameters)
{
    FUEAssistModelProfile Empty;
    TestTrue(TEXT("No trial: 0.5"), FMath::IsNearlyEqual(Empty.FormatReliability(), 0.5));
    FUEAssistModelProfile Measured;
    Measured.FormatTrials = 3;
    Measured.FormatPasses = 3;
    Measured.ToolTrials = 2;
    Measured.ToolPasses = 1;
    TestTrue(TEXT("Format (3+1)/(3+2)"), FMath::IsNearlyEqual(Measured.FormatReliability(), 0.8));
    TestTrue(TEXT("Tool (1+1)/(2+2)"), FMath::IsNearlyEqual(Measured.ToolReliability(), 0.5));
    TestTrue(TEXT("Agent = product"), FMath::IsNearlyEqual(Measured.AgentReliability(), 0.4));
    Measured.Billions = 27.0;
    TestEqual(TEXT("Large"), Measured.SizeClass(), FString(TEXT("large")));
    Measured.Billions = 8.0;
    TestEqual(TEXT("Medium"), Measured.SizeClass(), FString(TEXT("medium")));
    Measured.Billions = 1.5;
    TestEqual(TEXT("Small"), Measured.SizeClass(), FString(TEXT("small")));

    const FString Folder = TempFolder();
    const FStorePathScope Scope(FPaths::Combine(Folder, TEXT("profiles.json")));
    FGgufWriter Writer;
    Writer.String(TEXT("general.architecture"), TEXT("qwen3"));
    Writer.String(TEXT("general.size_label"), TEXT("9B"));
    Writer.UInt(TEXT("qwen3.block_count"), 2);
    Writer.UInt(TEXT("qwen3.context_length"), 32768);
    Writer.Tensor(TEXT("blk.0.attn_q.weight"));
    const FString ModelPath = FPaths::Combine(Folder, TEXT("m.gguf"));
    TestTrue(TEXT("Write GGUF"), Writer.Save(ModelPath));

    FUEAssistModelProfile Static = UEAssist::ModelProfiles::Get(ModelPath);
    TestFalse(TEXT("Not calibrated yet"), Static.bCalibrated);
    TestTrue(TEXT("Static facts"), FMath::IsNearlyEqual(Static.Billions, 9.0) && Static.ContextLength == 32768 && Static.Architecture == TEXT("qwen3"));

    Static.bCalibrated = true;
    Static.FormatTrials = 3;
    Static.FormatPasses = 2;
    Static.TokensPerSecond = 12.5;
    UEAssist::ModelProfiles::Store(Static);
    const FUEAssistModelProfile Loaded = UEAssist::ModelProfiles::Get(ModelPath);
    TestTrue(TEXT("Calibrated profile loaded"), Loaded.bCalibrated && Loaded.FormatPasses == 2 && FMath::IsNearlyEqual(Loaded.TokensPerSecond, 12.5));
    TestTrue(TEXT("Describe"), Loaded.Describe().Contains(TEXT("9.0B")) && Loaded.Describe().Contains(TEXT("12.5 tok/s")));

    // Another file at the same path (re-downloaded, other quantization): the old calibration no longer applies.
    Writer.Tensor(TEXT("blk.1.attn_q.weight"));
    TestTrue(TEXT("Rewrite GGUF"), Writer.Save(ModelPath));
    TestFalse(TEXT("Stale profile ignored"), UEAssist::ModelProfiles::Get(ModelPath).bCalibrated);

    IFileManager::Get().DeleteDirectory(*Folder, false, true);
    return true;
}

// Run evidence: Beta(1, 1) prior, exponential forgetting (gamma = 0.98), task merge, lower bound, tool outcomes.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistReliabilityMathTest, "UEAssist.ModelLibrary.Reliability", LibraryTestFlags)
bool FUEAssistReliabilityMathTest::RunTest(const FString& Parameters)
{
    using namespace UEAssist::Reliability;
    TestTrue(TEXT("Prior: 0.5"), FMath::IsNearlyEqual(Mean(0.0, 0.0), 0.5));
    TestTrue(TEXT("Laplace (3+1)/(3+2)"), FMath::IsNearlyEqual(Mean(3.0, 3.0), 0.8));

    // alpha <- gamma alpha + s, beta <- gamma beta + (1 - s).
    FUEAssistEvidence Two;
    Observe(Two, true);
    Observe(Two, false);
    TestTrue(TEXT("alpha = gamma * 1 + 0"), FMath::IsNearlyEqual(Two.Passes, Forgetting, 1e-12));
    TestTrue(TEXT("alpha + beta = gamma * 1 + 1"), FMath::IsNearlyEqual(Two.Trials, Forgetting + 1.0, 1e-12));
    TestEqual(TEXT("Two observations"), Two.Count, 2);

    // Memory: the evidence never exceeds 1 / (1 - gamma) = 50 observations, so the model is never certain.
    FUEAssistEvidence Long;
    for (int32 Index = 0; Index < 2000; ++Index)
    {
        Observe(Long, true);
    }
    TestTrue(TEXT("Saturates at 50 trials"), FMath::IsNearlyEqual(Long.Trials, 50.0, 1e-6) && FMath::IsNearlyEqual(Long.Passes, 50.0, 1e-6));
    TestTrue(TEXT("Never 100 %"), FMath::IsNearlyEqual(Mean(Long.Passes, Long.Trials), 51.0 / 52.0, 1e-6));

    // Drift (new llama.cpp build, new settings): after 2000 passes, failures bring the mean under 0.5 after
    // ln 0.5 / ln gamma = 34.3 of them, where a plain count would need 2000.
    FUEAssistEvidence Drift = Long;
    for (int32 Index = 0; Index < 34; ++Index)
    {
        Observe(Drift, false);
    }
    TestTrue(TEXT("34 failures: still >= 0.5"), Mean(Drift.Passes, Drift.Trials) >= 0.5);
    Observe(Drift, false);
    TestTrue(TEXT("35 failures: under 0.5"), Mean(Drift.Passes, Drift.Trials) < 0.5);

    // A task merged once at its end equals its steps observed one by one.
    FUEAssistEvidence Stored;
    for (const bool bPass : { true, true, false, true })
    {
        Observe(Stored, bPass);
    }
    FUEAssistEvidence Sequential = Stored;
    FUEAssistEvidence Task;
    for (const bool bPass : { false, true, true })
    {
        Observe(Sequential, bPass);
        Observe(Task, bPass);
    }
    Merge(Stored, Task);
    TestTrue(TEXT("Merge = sequential"), FMath::IsNearlyEqual(Stored.Passes, Sequential.Passes, 1e-12) && FMath::IsNearlyEqual(Stored.Trials, Sequential.Trials, 1e-12));
    TestEqual(TEXT("Merged count"), Stored.Count, 7);
    const FUEAssistEvidence Before = Stored;
    Merge(Stored, FUEAssistEvidence());
    TestTrue(TEXT("Empty task: no change"), Stored.Passes == Before.Passes && Stored.Trials == Before.Trials && Stored.Count == Before.Count);

    // Lower bound: under the mean, in [0, 1], higher with more evidence at the same observed rate.
    TestTrue(TEXT("Prior bound"), FMath::IsNearlyEqual(LowerBound(0.0, 0.0), 0.5 - LowerZ * FMath::Sqrt(1.0 / 12.0), 1e-9));
    const double Few = LowerBound(9.0, 10.0);
    const double Many = LowerBound(45.0, 50.0);
    TestTrue(TEXT("Under the mean"), Few < Mean(9.0, 10.0) && Many < Mean(45.0, 50.0));
    TestTrue(TEXT("More evidence, higher bound"), Many > Few);
    TestTrue(TEXT("In [0, 1]"), LowerBound(0.0, 50.0) >= 0.0 && LowerBound(50.0, 50.0) <= 1.0);

    // Tool outcome: what the model did, never what the user or the level decided.
    auto Is = [](const TOptional<bool>& Outcome, bool bExpected) { return Outcome.IsSet() && Outcome.GetValue() == bExpected; };
    TestTrue(TEXT("Worked: pass"), Is(ToolOutcome(false, false, false), true));
    TestTrue(TEXT("Error: fail"), Is(ToolOutcome(true, false, false), false));
    TestTrue(TEXT("Repeat: fail"), Is(ToolOutcome(true, true, false), false));
    TestFalse(TEXT("Declined: no evidence"), ToolOutcome(true, false, true).IsSet());
    TestTrue(TEXT("Verified write: pass"), Is(ToolOutcome(false, false, false, true), true));
    TestTrue(TEXT("Write not verified: fail"), Is(ToolOutcome(false, false, false, false), false));

    // Refusals are counted where every confirmation goes through.
    const uint32 Refusals = UEAssist::GetRefusalCount();
    UEAssist::SetConfirmOverrideForTests(false);
    UEAssist::Confirm(FText::GetEmpty(), FText::GetEmpty());
    UEAssist::SetConfirmOverrideForTests(true);
    UEAssist::Confirm(FText::GetEmpty(), FText::GetEmpty());
    UEAssist::SetConfirmOverrideForTests(TOptional<bool>());
    TestTrue(TEXT("One refusal counted"), UEAssist::GetRefusalCount() == Refusals + 1);
    return true;
}

// 0.8 profiles load unchanged; run evidence adds to the calibration and survives a JSON round trip.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistProfileLearningTest, "UEAssist.ModelLibrary.ProfileLearning", LibraryTestFlags)
bool FUEAssistProfileLearningTest::RunTest(const FString& Parameters)
{
    // Written by UE Assist 0.8 (no run evidence).
    const FString OldJson = TEXT("{\"path\":\"C:/Models/m.gguf\",\"file_size\":1234,\"architecture\":\"qwen3\",\"billions\":9,\"context_length\":32768,")
        TEXT("\"vision\":false,\"moe\":false,\"thinking\":true,\"calibrated\":true,\"format_trials\":3,\"format_passes\":3,\"tool_trials\":2,\"tool_passes\":1,")
        TEXT("\"tokens_per_second\":12.5,\"calibrated_utc\":\"2026-10-01T10:00:00.000Z\"}");
    FUEAssistModelProfile Old;
    TestTrue(TEXT("0.8 profile read"), FUEAssistModelProfile::FromJson(UEAssist::Json::Parse(OldJson), Old));
    TestTrue(TEXT("No run evidence"), Old.RunFormat.Count == 0 && Old.RunFormat.Trials == 0.0 && Old.RunTool.Count == 0 && Old.RunTool.Trials == 0.0);
    TestTrue(TEXT("Same reliabilities as 0.8"), FMath::IsNearlyEqual(Old.FormatReliability(), 0.8) && FMath::IsNearlyEqual(Old.ToolReliability(), 0.5) && FMath::IsNearlyEqual(Old.AgentReliability(), 0.4));
    TestEqual(TEXT("Same summary as 0.8"), Old.Describe(), FString(TEXT("9.0B, raisonnement, contexte max 32768, format 3/3, outils 1/2, 12.5 tok/s, fiabilité agent 40 %")));

    // Ten real steps: every answer valid, two tool calls failed (the first and the sixth).
    FUEAssistEvidence Format;
    FUEAssistEvidence Tool;
    for (int32 Index = 0; Index < 10; ++Index)
    {
        UEAssist::Reliability::Observe(Format, true);
        UEAssist::Reliability::Observe(Tool, Index % 5 != 0);
    }
    FUEAssistModelProfile Learned = Old;
    UEAssist::ModelProfiles::Learn(Learned, Format, Tool);
    TestTrue(TEXT("Calibration kept"), Learned.bCalibrated && Learned.FormatTrials == 3 && Learned.FormatPasses == 3 && Learned.ToolTrials == 2 && Learned.ToolPasses == 1);
    TestTrue(TEXT("Format = calibration + runs"), FMath::IsNearlyEqual(Learned.FormatReliability(), (3.0 + Format.Passes + 1.0) / (3.0 + Format.Trials + 2.0), 1e-12));
    // (1 + 7.39024 + 1) / (2 + 9.14636 + 2): the decayed weights of the two failures are gamma^9 and gamma^4.
    TestTrue(TEXT("Tool = calibration + runs"), FMath::IsNearlyEqual(Learned.ToolReliability(), 0.7142847, 1e-6));
    TestTrue(TEXT("Conservative bound under the mean"), Learned.AgentReliabilityLowerBound() < Learned.AgentReliability());
    TestTrue(TEXT("Summary counts the real steps"), Learned.Describe().Contains(TEXT("10 étape(s) réelle(s)")) && Learned.Describe().Contains(TEXT("format 3/3")));

    FUEAssistModelProfile Loaded;
    TestTrue(TEXT("Round trip"), FUEAssistModelProfile::FromJson(Learned.ToJson(), Loaded));
    TestTrue(TEXT("Evidence kept"), FMath::IsNearlyEqual(Loaded.RunTool.Passes, Learned.RunTool.Passes, 1e-9) && FMath::IsNearlyEqual(Loaded.RunTool.Trials, Learned.RunTool.Trials, 1e-9)
        && FMath::IsNearlyEqual(Loaded.RunFormat.Passes, Learned.RunFormat.Passes, 1e-9) && Loaded.RunFormat.Count == 10 && Loaded.RunTool.Count == 10);
    TestTrue(TEXT("Same reliability after reload"), FMath::IsNearlyEqual(Loaded.AgentReliability(), Learned.AgentReliability(), 1e-9));

    // A damaged file cannot make the model look better than the update rule allows.
    FUEAssistModelProfile Damaged;
    TestTrue(TEXT("Damaged evidence read"), FUEAssistModelProfile::FromJson(UEAssist::Json::Parse(TEXT("{\"path\":\"x\",\"run_tool\":{\"passes\":500,\"trials\":100,\"count\":-3}}")), Damaged));
    TestTrue(TEXT("Brought back in range"), FMath::IsNearlyEqual(Damaged.RunTool.Trials, 50.0, 1e-9) && FMath::IsNearlyEqual(Damaged.RunTool.Passes, 50.0, 1e-9) && Damaged.RunTool.Count == 0);
    return true;
}

// Real tasks: stored once per task, added to the earlier ones, kept by a recalibration, never given to another file.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistProfileRunsTest, "UEAssist.ModelLibrary.ProfileRuns", LibraryTestFlags)
bool FUEAssistProfileRunsTest::RunTest(const FString& Parameters)
{
    const FString Folder = TempFolder();
    const FStorePathScope Scope(FPaths::Combine(Folder, TEXT("profiles.json")));
    FGgufWriter Writer;
    Writer.String(TEXT("general.architecture"), TEXT("llama"));
    Writer.String(TEXT("general.size_label"), TEXT("8B"));
    Writer.UInt(TEXT("llama.block_count"), 2);
    Writer.Tensor(TEXT("blk.0.attn_q.weight"));
    const FString ModelPath = FPaths::Combine(Folder, TEXT("agent.gguf"));
    TestTrue(TEXT("Write GGUF"), Writer.Save(ModelPath));

    const FUEAssistModelProfile Snapshot = UEAssist::ModelProfiles::Get(ModelPath);
    FUEAssistEvidence Format;
    FUEAssistEvidence Tool;
    TestFalse(TEXT("No step: nothing stored"), UEAssist::ModelProfiles::RecordRun(Snapshot, Format, Tool));
    TestFalse(TEXT("No store file yet"), FPaths::FileExists(UEAssist::ModelProfiles::GetStorePath()));

    for (int32 Index = 0; Index < 4; ++Index)
    {
        UEAssist::Reliability::Observe(Format, true);
    }
    UEAssist::Reliability::Observe(Tool, true);
    UEAssist::Reliability::Observe(Tool, false);
    FUEAssistModelProfile First;
    TestTrue(TEXT("Task stored"), UEAssist::ModelProfiles::RecordRun(Snapshot, Format, Tool, &First));
    FUEAssistModelProfile Loaded = UEAssist::ModelProfiles::Get(ModelPath);
    TestTrue(TEXT("Uncalibrated model learned"), !Loaded.bCalibrated && Loaded.RunFormat.Count == 4 && Loaded.RunTool.Count == 2);
    TestTrue(TEXT("Stored = returned"), FMath::IsNearlyEqual(Loaded.AgentReliability(), First.AgentReliability(), 1e-9));
    TestTrue(TEXT("Summary"), Loaded.Describe().Contains(TEXT("non étalonné")) && Loaded.Describe().Contains(TEXT("4 étape(s) réelle(s)")));
    TestFalse(TEXT("No temporary file left"), FPaths::FileExists(UEAssist::ModelProfiles::GetStorePath() + TEXT(".tmp")));

    // A second task: the first one is forgotten by gamma^(steps of the second).
    TestTrue(TEXT("Second task stored"), UEAssist::ModelProfiles::RecordRun(Snapshot, Format, Tool));
    FUEAssistEvidence Expected = First.RunFormat;
    UEAssist::Reliability::Merge(Expected, Format);
    Loaded = UEAssist::ModelProfiles::Get(ModelPath);
    TestTrue(TEXT("Added to the first"), Loaded.RunFormat.Count == 8 && FMath::IsNearlyEqual(Loaded.RunFormat.Trials, Expected.Trials, 1e-9));

    // Recalibration: the calibration counts are those of the new run, stored as before; the run evidence stays.
    const TSharedRef<FUEAssistModelCalibrator> Calibrator = MakeShared<FUEAssistModelCalibrator>();
    FString CalibrationError = TEXT("not finished");
    Calibrator->Run(MakeShared<FCannedProbeProvider>(), ModelPath, nullptr, [&CalibrationError](const FUEAssistModelProfile&, const FString& Error) { CalibrationError = Error; });
    TestTrue(TEXT("Calibration done"), CalibrationError.IsEmpty());
    Loaded = UEAssist::ModelProfiles::Get(ModelPath);
    TestTrue(TEXT("Calibration stored as before"), Loaded.bCalibrated && Loaded.FormatTrials == 3 && Loaded.FormatPasses == 3 && Loaded.ToolTrials == 2 && Loaded.ToolPasses == 2
        && FMath::IsNearlyEqual(Loaded.TokensPerSecond, 20.0));
    TestEqual(TEXT("Run evidence kept"), Loaded.RunFormat.Count, 8);

    // The file changed during a task: its steps are not given to the new file, which starts fresh.
    Writer.Tensor(TEXT("blk.1.attn_q.weight"));
    TestTrue(TEXT("Rewrite GGUF"), Writer.Save(ModelPath));
    TestFalse(TEXT("Other file: not stored"), UEAssist::ModelProfiles::RecordRun(Snapshot, Format, Tool));
    TestEqual(TEXT("New file: no evidence"), UEAssist::ModelProfiles::Get(ModelPath).RunFormat.Count, 0);

    IFileManager::Get().DeleteDirectory(*Folder, false, true);
    return true;
}

// Calibration probes: real agent schema, scored on tool choice and arguments.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistCalibratorTest, "UEAssist.ModelLibrary.Calibrator", LibraryTestFlags)
bool FUEAssistCalibratorTest::RunTest(const FString& Parameters)
{
    for (int32 Index = 0; Index < FUEAssistModelCalibrator::ProbeCount; ++Index)
    {
        const FUEAssistRequest Probe = FUEAssistModelCalibrator::MakeProbe(Index);
        TestTrue(FString::Printf(TEXT("Probe %d constrained"), Index), Probe.ResponseSchema.IsValid() && !Probe.Prompt.IsEmpty());
    }
    TestTrue(TEXT("Write probe shows the observation"), FUEAssistModelCalibrator::MakeProbe(1).Prompt.Contains(TEXT("3.141593")));

    bool bFormat = false;
    TestTrue(TEXT("list_actors passes"), FUEAssistModelCalibrator::Score(0, TEXT("{\"thought\":\"t\",\"action\":{\"tool\":\"list_actors\",\"args\":{\"filter\":\"DirectionalLight\"}}}"), bFormat) && bFormat);
    TestFalse(TEXT("Wrong tool fails"), FUEAssistModelCalibrator::Score(0, TEXT("{\"thought\":\"t\",\"action\":{\"tool\":\"get_actor\",\"args\":{\"actor\":\"Sun\",\"filter\":\"\"}}}"), bFormat));
    TestTrue(TEXT("...but the format was right"), bFormat);
    TestTrue(TEXT("set_property passes"), FUEAssistModelCalibrator::Score(1, TEXT("{\"thought\":\"t\",\"action\":{\"tool\":\"set_property\",\"args\":{\"actor\":\"sun\",\"property\":\"LightComponent.Intensity\",\"value\":\"8.0\"}}}"), bFormat));
    TestFalse(TEXT("Wrong value fails"), FUEAssistModelCalibrator::Score(1, TEXT("{\"thought\":\"t\",\"action\":{\"tool\":\"set_property\",\"args\":{\"actor\":\"Sun\",\"property\":\"Intensity\",\"value\":\"3\"}}}"), bFormat));
    TestTrue(TEXT("Final answer passes"), FUEAssistModelCalibrator::Score(2, TEXT("{\"thought\":\"t\",\"action\":{\"tool\":\"final_answer\",\"args\":{\"answer\":\"Hello!\"}}}"), bFormat));
    TestFalse(TEXT("Free text fails"), FUEAssistModelCalibrator::Score(2, TEXT("Hello!"), bFormat));
    TestFalse(TEXT("...and is a format failure"), bFormat);
    return true;
}

// Real calibration (UE_ASSIST_TEST_GGUF): the three probes on the real model, profile stored in a temporary file.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistRealCalibrationTest, "UEAssist.Integration.Calibration", LibraryTestFlags)
bool FUEAssistRealCalibrationTest::RunTest(const FString& Parameters)
{
    const FString Model = FPlatformMisc::GetEnvironmentVariable(TEXT("UE_ASSIST_TEST_GGUF"));
    if (Model.IsEmpty() || !FPaths::FileExists(Model))
    {
        AddInfo(TEXT("UE_ASSIST_TEST_GGUF non défini : test ignoré."));
        return true;
    }
    struct FState
    {
        TSharedPtr<FUEAssistResourceGovernor> Governor;
        TSharedPtr<FLocalLlamaServer> Server;
        TSharedPtr<FProviderRegistry> Providers;
        TSharedPtr<FUEAssistModelCalibrator> Calibrator;
        FUEAssistModelProfile Result;
        FString Error;
        FString Folder;
        bool bDone = false;
        double Start = 0.0;
        FString OldModel;
        int32 OldPort = 0;
    };
    UUEAssistSettings* Settings = GetMutableDefault<UUEAssistSettings>();
    const TSharedRef<FState> State = MakeShared<FState>();
    State->OldModel = Settings->MainModelPath.FilePath;
    State->OldPort = Settings->ServerPort;
    Settings->MainModelPath.FilePath = Model;
    Settings->ServerPort = 8098;
    State->Folder = TempFolder();
    UEAssist::ModelProfiles::SetStorePathForTests(FPaths::Combine(State->Folder, TEXT("profiles.json")));
    State->Governor = MakeShared<FUEAssistResourceGovernor>();
    State->Server = MakeShared<FLocalLlamaServer>();
    State->Providers = MakeShared<FProviderRegistry>();
    State->Providers->Initialize(State->Server.ToSharedRef(), State->Governor.ToSharedRef());
    State->Calibrator = MakeShared<FUEAssistModelCalibrator>();
    State->Start = FPlatformTime::Seconds();
    const TSharedPtr<IUEAssistProvider> Provider = State->Providers->Find(TEXT("local-director"));
    if (!TestTrue(TEXT("Local provider"), Provider.IsValid()))
    {
        return true;
    }
    State->Calibrator->Run(Provider.ToSharedRef(), Model, [](const FString&) {}, [State](const FUEAssistModelProfile& Profile, const FString& Error)
    {
        State->Result = Profile;
        State->Error = Error;
        State->bDone = true;
    });

    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, Settings, Model]() -> bool
    {
        if (!State->bDone && FPlatformTime::Seconds() - State->Start < 3000.0)
        {
            return false;
        }
        AddInfo(FString::Printf(TEXT("Étalonnage en %.0f s : %s %s"), FPlatformTime::Seconds() - State->Start, *State->Result.Describe(), *State->Error));
        TestTrue(TEXT("Calibration finished"), State->bDone && State->Error.IsEmpty() && State->Result.bCalibrated);
        TestEqual(TEXT("Three format trials"), State->Result.FormatTrials, FUEAssistModelCalibrator::ProbeCount);
        TestTrue(TEXT("Profile stored"), UEAssist::ModelProfiles::Get(Model).bCalibrated);
        State->Calibrator->Cancel();
        State->Server->Stop(TEXT("Fin du test d'étalonnage."));
        State->Providers->Shutdown();
        Settings->MainModelPath.FilePath = State->OldModel;
        Settings->ServerPort = State->OldPort;
        UEAssist::ModelProfiles::SetStorePathForTests(FString());
        IFileManager::Get().DeleteDirectory(*State->Folder, false, true);
        return true;
    }));
    return true;
}

#endif
