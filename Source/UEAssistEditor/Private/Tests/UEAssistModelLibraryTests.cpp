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
