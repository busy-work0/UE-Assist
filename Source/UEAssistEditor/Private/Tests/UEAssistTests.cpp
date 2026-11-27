#include "AI/AgentOrchestrator.h"
#include "AI/CapabilityRouter.h"
#include "AI/LocalLlamaServer.h"
#include "AI/ProviderRegistry.h"
#include "Core/UEAssistGguf.h"
#include "UEAssistSettings.h"
#include "Runtime/UEAssistResourceGovernor.h"
#include "Core/UEAssistJson.h"
#include "Core/UEAssistPlacement.h"
#include "Core/UEAssistSse.h"
#include "Core/UEAssistTuning.h"
#include "Media/OnlineMediaJobProvider.h"
#include "HAL/PlatformMisc.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Tools/UEAssistToolRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
    constexpr EAutomationTestFlags TestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter;

    // Minimal GGUF v3 writer for header tests.
    struct FGgufWriter
    {
        TArray<uint8> Bytes;

        void U32(uint32 Value) { Bytes.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value)); }
        void U64(uint64 Value) { Bytes.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value)); }
        void Str(const ANSICHAR* Text)
        {
            const uint64 Len = FCStringAnsi::Strlen(Text);
            U64(Len);
            Bytes.Append(reinterpret_cast<const uint8*>(Text), static_cast<int32>(Len));
        }
        void KvU32(const ANSICHAR* Key, uint32 Value) { Str(Key); U32(4); U32(Value); }
        void KvStr(const ANSICHAR* Key, const ANSICHAR* Value) { Str(Key); U32(8); Str(Value); }
        void Tensor(const ANSICHAR* Name, uint64 Offset) { Str(Name); U32(1); U64(64); U32(0); U64(Offset); }
    };
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistRouterTest, "UEAssist.Router.Classify", TestFlags)
bool FUEAssistRouterTest::RunTest(const FString& Parameters)
{
    TestEqual(TEXT("Error beats 'système'"), FCapabilityRouter::Classify(TEXT("Corrige l'erreur de compilation dans le système d'inventaire"), false), EUEAssistTaskClass::Debug);
    TestEqual(TEXT("C++ function is code"), FCapabilityRouter::Classify(TEXT("Écris une fonction C++ pour le saut"), false), EUEAssistTaskClass::Code);
    TestNotEqual(TEXT("'encode' is not 'code'"), FCapabilityRouter::Classify(TEXT("Encode les données"), false), EUEAssistTaskClass::Code);
    TestNotEqual(TEXT("'invalide' is not 'valide'"), FCapabilityRouter::Classify(TEXT("Ce paramètre est invalide"), false), EUEAssistTaskClass::Review);
    TestEqual(TEXT("Texture is image"), FCapabilityRouter::Classify(TEXT("Génère une texture de mousse"), false), EUEAssistTaskClass::MediaImage);
    TestEqual(TEXT("Plan-only forces planning"), FCapabilityRouter::Classify(TEXT("Écris une fonction"), true), EUEAssistTaskClass::Planning);
    TestEqual(TEXT("Plants are not crashes"), FCapabilityRouter::Classify(TEXT("Place des plantes autour du lac"), false), EUEAssistTaskClass::General);

    const TArray<FString> Words = FCapabilityRouter::Tokenize(TEXT("Modifie Build.cs, puis UCLASS."));
    TestTrue(TEXT("Keeps build.cs"), Words.Contains(TEXT("build.cs")));
    TestTrue(TEXT("Strips trailing dot"), Words.Contains(TEXT("uclass")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistSseTest, "UEAssist.Stream.SseUtf8", TestFlags)
bool FUEAssistSseTest::RunTest(const FString& Parameters)
{
    const FString Source = TEXT(": comment\r\nevent: message\r\ndata: {\"t\":\"forêt é\"}\r\n\r\ndata: line1\ndata: line2\n\n");
    const FTCHARToUTF8 Utf8(*Source);
    const uint8* Bytes = reinterpret_cast<const uint8*>(Utf8.Get());
    const int32 Num = Utf8.Length();

    // Split inside the two-byte "ê" sequence.
    int32 Split = 0;
    for (int32 Index = 0; Index < Num; ++Index)
    {
        if (Bytes[Index] == 0xC3)
        {
            Split = Index + 1;
            break;
        }
    }
    TestTrue(TEXT("Found a multi-byte character"), Split > 0);

    TArray<FString> Events;
    TArray<FString> Datas;
    FUEAssistSseParser Parser;
    auto Collect = [&Events, &Datas](const FString& Event, const FString& Data)
    {
        Events.Add(Event);
        Datas.Add(Data);
    };
    Parser.Feed(Bytes, Split, Collect);
    Parser.Feed(Bytes + Split, Num - Split, Collect);
    Parser.Flush(Collect);

    if (TestEqual(TEXT("Two events"), Datas.Num(), 2))
    {
        TestEqual(TEXT("UTF-8 survives the split"), Datas[0], FString(TEXT("{\"t\":\"forêt é\"}")));
        TestEqual(TEXT("Event name"), Events[0], FString(TEXT("message")));
        TestEqual(TEXT("Multi-line data"), Datas[1], FString(TEXT("line1\nline2")));
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistTuningTest, "UEAssist.Tuning.Formula", TestFlags)
bool FUEAssistTuningTest::RunTest(const FString& Parameters)
{
    constexpr int64 MiB = 1024 * 1024;
    FUEAssistTuningInput Input;
    Input.Model.bValid = true;
    Input.Model.BlockCount = 28;
    Input.Model.ContextLength = 32768;
    Input.Model.HeadCountKv = 4;
    Input.Model.KeyLength = 128;
    Input.Model.ValueLength = 128;
    Input.Model.RepeatingLayerBytes = 28 * 140 * MiB;
    Input.bDevicesProbed = true;
    Input.bHasGpu = true;
    Input.Gpu.FreeMiB = 3300;
    Input.Gpu.TotalMiB = 6144;
    Input.MarginGB = 1.5f;
    Input.PhysicalCores = 8;
    Input.Caps.bIsServer = true;
    Input.Caps.bKvCacheType = true;
    Input.Caps.bFlashAttnValue = true;
    Input.Caps.bNoUi = true;
    Input.Caps.bReasoningBudget = true;

    // RTX 3050 6 GB with the editor open, 7B Q4 model, balanced profile.
    const FUEAssistTuning Balanced = UEAssist::Tuning::Compute(Input);
    TestEqual(TEXT("Balanced context"), Balanced.ContextSize, 8192);
    TestEqual(TEXT("Quantized KV cache"), Balanced.KvCacheType, FString(TEXT("q8_0")));
    TestEqual(TEXT("Layers from the formula"), Balanced.GpuLayers, 7);
    TestEqual(TEXT("Threads = cores - 2"), Balanced.Threads, 6);
    TestFalse(TEXT("Honest advice when under half on GPU"), Balanced.Advice.IsEmpty());

    const FString Args = UEAssist::Tuning::BuildServerArguments(Balanced, Input.Caps, TEXT("C:/Models/m.gguf"), 8089, FString(), true);
    TestTrue(TEXT("-ngl passed"), Args.Contains(TEXT("-ngl 7")));
    TestTrue(TEXT("KV type passed"), Args.Contains(TEXT("-ctk q8_0 -ctv q8_0")));
    TestTrue(TEXT("Flash attention value syntax"), Args.Contains(TEXT("-fa on")));
    TestTrue(TEXT("Loopback port"), Args.Contains(TEXT("--host 127.0.0.1 --port 8089")));
    TestTrue(TEXT("Current UI switch"), Args.Contains(TEXT("--no-ui")));
    TestTrue(TEXT("Thinking disabled"), Args.Contains(TEXT("--reasoning-budget 0")));
    TestFalse(TEXT("Thinking allowed"), UEAssist::Tuning::BuildServerArguments(Balanced, Input.Caps, TEXT("m.gguf"), 8089, FString(), false).Contains(TEXT("--reasoning-budget")));

    FUEAssistTuningInput Fit = Input;
    Fit.Caps.bFitTarget = true;
    const FUEAssistTuning FitTuning = UEAssist::Tuning::Compute(Fit);
    TestTrue(TEXT("llama.cpp --fit used when available"), FitTuning.bUseFit);
    TestEqual(TEXT("-ngl left to --fit"), FitTuning.GpuLayers, -1);
    TestEqual(TEXT("Unreal margin as fit target"), FitTuning.FitTargetMiB, 1536);

    // Windows: llama.cpp does not see the 2 GB held by the editor, so they are added to its margin.
    Fit.OtherProcessesMiB = 2000;
    TestEqual(TEXT("Fit margin includes other applications"), UEAssist::Tuning::Compute(Fit).FitTargetMiB, 3536);

    FUEAssistTuningInput Fallback = Input;
    Fallback.FallbackLevel = 1;
    TestEqual(TEXT("Fallback 1 halves the context"), UEAssist::Tuning::Compute(Fallback).ContextSize, 4096);
    Fallback.FallbackLevel = 4;
    TestEqual(TEXT("Fallback 4 is CPU only"), UEAssist::Tuning::Compute(Fallback).GpuLayers, 0);

    FUEAssistTuningInput Manual = Input;
    Manual.GpuLayersOverride = 12;
    TestEqual(TEXT("Manual value wins"), UEAssist::Tuning::Compute(Manual).GpuLayers, 12);

    FUEAssistTuningInput Quality = Input;
    Quality.Profile = EUEAssistPerformanceProfile::Quality;
    const FUEAssistTuning QualityTuning = UEAssist::Tuning::Compute(Quality);
    TestEqual(TEXT("Quality context"), QualityTuning.ContextSize, 16384);
    TestEqual(TEXT("Quality keeps f16 KV"), QualityTuning.KvCacheType, FString(TEXT("f16")));

    FUEAssistTuningInput NoGpu = Input;
    NoGpu.bHasGpu = false;
    TestEqual(TEXT("No GPU detected -> CPU"), UEAssist::Tuning::Compute(NoGpu).GpuLayers, 0);

    TestEqual(TEXT("Adaptive timeout"), UEAssist::Tuning::RequestTimeout(2000, 20.0, 900.0f), 210.0f);
    TestEqual(TEXT("Timeout without measurement"), UEAssist::Tuning::RequestTimeout(2000, 0.0, 900.0f), 900.0f);
    TestEqual(TEXT("Timeout ceiling"), UEAssist::Tuning::RequestTimeout(100000, 1.0, 900.0f), 900.0f);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistServerOutputTest, "UEAssist.Tuning.ServerOutput", TestFlags)
bool FUEAssistServerOutputTest::RunTest(const FString& Parameters)
{
    const FString Help = TEXT(
        "--host HOST  ip address to listen\n"
        "--port PORT  port to listen\n"
        "--list-devices  print list of available devices and exit\n"
        "-fa,  --flash-attn [on|off|auto]  set Flash Attention use ('on', 'off', or 'auto', default: 'auto')\n"
        "-ctk, --cache-type-k TYPE  KV cache data type for K\n"
        "--fit-target MiB  target margin per device for --fit\n"
        "--log-file FNAME  Log to file\n"
        "--ui-mcp-proxy, --webui-mcp-proxy, --no-ui-mcp-proxy, --no-webui-mcp-proxy\n"
        "--ui,  --webui, --no-ui, --no-webui     whether to enable the Web UI (default: enabled)\n"
        "--reasoning-budget N  token budget for thinking\n");
    const FUEAssistServerCaps Caps = UEAssist::Tuning::ParseHelp(Help);
    TestTrue(TEXT("Server detected"), Caps.bIsServer);
    TestTrue(TEXT("Flash attention takes a value"), Caps.bFlashAttnValue);
    TestTrue(TEXT("Fit target"), Caps.bFitTarget);
    TestTrue(TEXT("List devices"), Caps.bListDevices);
    TestTrue(TEXT("--no-ui"), Caps.bNoUi);
    TestTrue(TEXT("Reasoning budget"), Caps.bReasoningBudget);
    TestFalse(TEXT("A longer option is not the option"), UEAssist::Tuning::HasOption(TEXT("--no-webui-mcp-proxy  proxy\n"), TEXT("--no-webui")));
    TestTrue(TEXT("Comma-separated aliases"), UEAssist::Tuning::HasOption(TEXT("--ui, --webui, --no-ui, --no-webui  x"), TEXT("--no-webui")));
    TestFalse(TEXT("llama-cli is not a server"), UEAssist::Tuning::ParseHelp(TEXT("-m FNAME model path\n-cnv conversation mode\n")).bIsServer);

    const TArray<FUEAssistDeviceInfo> Devices = UEAssist::Tuning::ParseListDevices(TEXT("Available devices:\n  CUDA0: NVIDIA GeForce RTX 3050 (6143 MiB, 5120 MiB free)\n"));
    if (TestEqual(TEXT("One GPU"), Devices.Num(), 1))
    {
        TestEqual(TEXT("Device name"), Devices[0].Name, FString(TEXT("CUDA0")));
        TestEqual(TEXT("Description"), Devices[0].Description, FString(TEXT("NVIDIA GeForce RTX 3050")));
        TestEqual(TEXT("Total"), Devices[0].TotalMiB, static_cast<int64>(6143));
        TestEqual(TEXT("Free"), Devices[0].FreeMiB, static_cast<int64>(5120));
    }

    const TArray<FUEAssistDeviceInfo> Smi = UEAssist::Tuning::ParseNvidiaSmi(TEXT("NVIDIA GeForce RTX 3050 6GB Laptop GPU, 6144, 1864\n"));
    if (TestEqual(TEXT("nvidia-smi GPU"), Smi.Num(), 1))
    {
        TestEqual(TEXT("nvidia-smi name"), Smi[0].Description, FString(TEXT("NVIDIA GeForce RTX 3050 6GB Laptop GPU")));
        TestEqual(TEXT("nvidia-smi free"), Smi[0].FreeMiB, static_cast<int64>(1864));
    }
    TestEqual(TEXT("nvidia-smi error text ignored"), UEAssist::Tuning::ParseNvidiaSmi(TEXT("NVIDIA-SMI has failed because it couldn't communicate with the driver.")).Num(), 0);

    int32 Offloaded = 0;
    int32 Total = 0;
    TestTrue(TEXT("Offload line parsed"), UEAssist::Tuning::ParseOffloadedLayers(TEXT("load_tensors: offloaded 12/29 layers to GPU\n"), Offloaded, Total));
    TestEqual(TEXT("Offloaded"), Offloaded, 12);
    TestEqual(TEXT("Total"), Total, 29);
    TestTrue(TEXT("OOM detected"), UEAssist::Tuning::LooksLikeOutOfMemory(TEXT("allocating 5000 MiB on device 0: cudaMalloc failed: out of memory")));
    TestFalse(TEXT("Normal log is not OOM"), UEAssist::Tuning::LooksLikeOutOfMemory(TEXT("server is listening on http://127.0.0.1:8089")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistGgufTest, "UEAssist.Gguf.Header", TestFlags)
bool FUEAssistGgufTest::RunTest(const FString& Parameters)
{
    FGgufWriter Writer;
    Writer.U32(0x46554747u);
    Writer.U32(3);
    Writer.U64(3);
    Writer.U64(7);
    Writer.KvStr("general.architecture", "llama");
    Writer.KvU32("llama.block_count", 2);
    Writer.KvU32("llama.context_length", 4096);
    Writer.KvU32("llama.embedding_length", 64);
    Writer.KvU32("llama.attention.head_count", 8);
    Writer.KvU32("llama.attention.head_count_kv", 2);
    Writer.Str("tokenizer.ggml.tokens");
    Writer.U32(9);
    Writer.U32(8);
    Writer.U64(3);
    Writer.Str("a");
    Writer.Str("b");
    Writer.Str("c");
    Writer.Tensor("token_embd.weight", 0);
    Writer.Tensor("blk.0.attn_q.weight", 1000);
    Writer.Tensor("blk.1.attn_q.weight", 3000);

    const int64 DataStart = ((Writer.Bytes.Num() + 31) / 32) * 32;
    const int64 FileSize = DataStart + 5000;

    bool bNeedMore = false;
    const FUEAssistGgufInfo Info = UEAssist::Gguf::ParseHeader(Writer.Bytes, FileSize, bNeedMore);
    TestTrue(TEXT("Valid header"), Info.bValid);
    TestFalse(TEXT("Complete header"), bNeedMore);
    TestEqual(TEXT("Architecture"), Info.Architecture, FString(TEXT("llama")));
    TestEqual(TEXT("Blocks"), Info.BlockCount, 2);
    TestEqual(TEXT("KV heads"), Info.HeadCountKv, 2);
    TestEqual(TEXT("Head dim derived"), Info.KeyLength, 8);
    TestEqual(TEXT("Layer bytes from offsets"), Info.RepeatingLayerBytes, static_cast<int64>(4000));
    TestEqual(TEXT("Non-layer bytes"), Info.NonRepeatingBytes, static_cast<int64>(1000));
    TestEqual(TEXT("Average layer"), Info.AverageLayerBytes(), static_cast<int64>(2000));

    TArray<uint8> Truncated = Writer.Bytes;
    Truncated.SetNum(Truncated.Num() / 2);
    UEAssist::Gguf::ParseHeader(Truncated, FileSize, bNeedMore);
    TestTrue(TEXT("Truncated header asks for more data"), bNeedMore);
    return true;
}

// Optional: set UE_ASSIST_TEST_GGUF to a real model (and UE_ASSIST_TEST_FREE_VRAM_MIB) to check the reader and the tuning on it.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistRealGgufTest, "UEAssist.Gguf.RealFile", TestFlags)
bool FUEAssistRealGgufTest::RunTest(const FString& Parameters)
{
    const FString Path = FPlatformMisc::GetEnvironmentVariable(TEXT("UE_ASSIST_TEST_GGUF"));
    if (Path.IsEmpty() || !FPaths::FileExists(Path))
    {
        AddInfo(TEXT("UE_ASSIST_TEST_GGUF non défini : test ignoré."));
        return true;
    }

    const double Start = FPlatformTime::Seconds();
    const FUEAssistGgufInfo Info = UEAssist::Gguf::ReadInfo(Path);
    constexpr double MiB = 1024.0 * 1024.0;
    AddInfo(FString::Printf(TEXT("%s : arch=%s blocks=%d ctx=%d embd=%d heads=%d kv_heads=%d key=%d value=%d experts=%d couche=%.1f Mio hors-couches=%.1f Mio lu en %.2f s"),
        *FPaths::GetCleanFilename(Path), *Info.Architecture, Info.BlockCount, Info.ContextLength, Info.EmbeddingLength, Info.HeadCount, Info.HeadCountKv,
        Info.KeyLength, Info.ValueLength, Info.ExpertCount, Info.AverageLayerBytes() / MiB, Info.NonRepeatingBytes / MiB, FPlatformTime::Seconds() - Start));
    TestTrue(TEXT("Real GGUF parsed"), Info.bValid);
    TestTrue(TEXT("Tensor sizes add up"), Info.RepeatingLayerBytes > 0 && Info.RepeatingLayerBytes + Info.NonRepeatingBytes <= Info.FileSize);

    FUEAssistTuningInput Input;
    Input.Model = Info;
    Input.bDevicesProbed = true;
    Input.bHasGpu = true;
    const FString FreeVram = FPlatformMisc::GetEnvironmentVariable(TEXT("UE_ASSIST_TEST_FREE_VRAM_MIB"));
    Input.Gpu.FreeMiB = FreeVram.IsEmpty() ? 3300 : FCString::Atoi64(*FreeVram);
    Input.PhysicalCores = FPlatformMisc::NumberOfCores();
    Input.Caps.bIsServer = true;
    Input.Caps.bKvCacheType = true;
    Input.Caps.bFlashAttnValue = true;
    const FUEAssistTuning Tuning = UEAssist::Tuning::Compute(Input);
    AddInfo(FString::Join(Tuning.Reasons, TEXT(" ")) + TEXT(" ") + Tuning.Advice);
    TestTrue(TEXT("Layer count within the model"), Tuning.GpuLayers >= 0 && Tuning.GpuLayers <= Info.BlockCount);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistPlanTest, "UEAssist.Tools.PlanValidation", TestFlags)
bool FUEAssistPlanTest::RunTest(const FString& Parameters)
{
    const FUEAssistToolRegistry Registry;
    FUEAssistActionPlan Plan;
    FString Error;

    const FString Valid = TEXT("Voici le plan :\n```json\n{\"summary\":\"ok\",\"actions\":[{\"tool\":\"place_grid\",\"args\":{\"shape\":\"cube\",\"rows\":2,\"cols\":3,\"spacing\":200,\"center_x\":0,\"center_y\":0,\"scale\":1}}]}\n```");
    TestTrue(TEXT("Plan parsed out of prose and fences"), FUEAssistToolRegistry::ParsePlan(Valid, Plan, Error));
    TestTrue(TEXT("Valid plan accepted"), Registry.ValidatePlan(Plan, Error));

    auto Rejects = [this, &Registry](const TCHAR* What, const FString& Json)
    {
        FUEAssistActionPlan Candidate;
        FString CandidateError;
        const bool bParsed = FUEAssistToolRegistry::ParsePlan(Json, Candidate, CandidateError);
        TestFalse(What, bParsed && Registry.ValidatePlan(Candidate, CandidateError));
    };
    Rejects(TEXT("Unknown tool"), TEXT("{\"summary\":\"\",\"actions\":[{\"tool\":\"delete_project\",\"args\":{}}]}"));
    Rejects(TEXT("Read tool is not plannable"), TEXT("{\"summary\":\"\",\"actions\":[{\"tool\":\"get_current_map_info\",\"args\":{}}]}"));
    Rejects(TEXT("Out of range"), TEXT("{\"summary\":\"\",\"actions\":[{\"tool\":\"place_grid\",\"args\":{\"shape\":\"cube\",\"rows\":50,\"cols\":3,\"spacing\":200,\"center_x\":0,\"center_y\":0,\"scale\":1}}]}"));
    Rejects(TEXT("Missing argument"), TEXT("{\"summary\":\"\",\"actions\":[{\"tool\":\"place_grid\",\"args\":{\"shape\":\"cube\",\"rows\":2}}]}"));
    Rejects(TEXT("Unknown argument"), TEXT("{\"summary\":\"\",\"actions\":[{\"tool\":\"setup_lighting\",\"args\":{\"preset\":\"day\",\"hack\":1}}]}"));
    Rejects(TEXT("Bad enum"), TEXT("{\"summary\":\"\",\"actions\":[{\"tool\":\"setup_lighting\",\"args\":{\"preset\":\"disco\"}}]}"));
    Rejects(TEXT("Integer required"), TEXT("{\"summary\":\"\",\"actions\":[{\"tool\":\"place_grid\",\"args\":{\"shape\":\"cube\",\"rows\":2.5,\"cols\":3,\"spacing\":200,\"center_x\":0,\"center_y\":0,\"scale\":1}}]}"));
    Rejects(TEXT("Actor budget"), TEXT("{\"summary\":\"\",\"actions\":[{\"tool\":\"scatter_shapes\",\"args\":{\"shape\":\"cube\",\"count\":450,\"center_x\":0,\"center_y\":0,\"radius\":5000,\"min_spacing\":0,\"seed\":1,\"scale_min\":1,\"scale_max\":1}}]}"));
    Rejects(TEXT("Not JSON"), TEXT("Je ne peux pas faire ça."));

    const TSharedRef<FJsonObject> Schema = Registry.BuildPlanSchema();
    TestFalse(TEXT("Closed root object"), Schema->GetBoolField(TEXT("additionalProperties")));
    const TSharedPtr<FJsonValue> Variants = UEAssist::Json::GetPath(Schema, TEXT("properties.actions.items.anyOf"));
    const int32 Plannable = Registry.GetTools().FilterByPredicate([](const FUEAssistToolDef& Tool) { return Tool.bPlannable; }).Num();
    TestTrue(TEXT("One schema variant per plannable tool"), Variants.IsValid() && Variants->AsArray().Num() == Plannable);
    TestTrue(TEXT("Manifest lists real tools only"), Registry.GetToolManifestJson().Contains(TEXT("scatter_shapes")) && !Registry.GetToolManifestJson().Contains(TEXT("spawn_sandbox_cubes")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistSandboxTest, "UEAssist.Tools.SandboxRoots", TestFlags)
bool FUEAssistSandboxTest::RunTest(const FString& Parameters)
{
    const TArray<FString> Roots = { TEXT("/Game/UEAssist/AI_Sandbox/") };
    TestTrue(TEXT("Inside"), FUEAssistToolRegistry::IsInsideAllowedRoots(TEXT("/Game/UEAssist/AI_Sandbox/Maps/Test"), Roots));
    TestTrue(TEXT("Root itself"), FUEAssistToolRegistry::IsInsideAllowedRoots(TEXT("/Game/UEAssist/AI_Sandbox"), Roots));
    TestTrue(TEXT("Case-insensitive like Unreal"), FUEAssistToolRegistry::IsInsideAllowedRoots(TEXT("/game/ueassist/ai_sandbox/Map"), Roots));
    TestFalse(TEXT("Sibling with same prefix"), FUEAssistToolRegistry::IsInsideAllowedRoots(TEXT("/Game/UEAssist/AI_Sandbox2/Map"), Roots));
    TestFalse(TEXT("Outside"), FUEAssistToolRegistry::IsInsideAllowedRoots(TEXT("/Game/Maps/Main"), Roots));
    TestFalse(TEXT("Empty root never matches"), FUEAssistToolRegistry::IsInsideAllowedRoots(TEXT("/Game/Maps/Main"), { TEXT("") }));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistJsonTest, "UEAssist.Json.Helpers", TestFlags)
bool FUEAssistJsonTest::RunTest(const FString& Parameters)
{
    const TSharedPtr<FJsonObject> Workflow = UEAssist::Json::Parse(TEXT("{\"3\":{\"inputs\":{\"seed\":\"{{seed}}\",\"text\":\"a {{prompt}} b\"}}}"));
    TestTrue(TEXT("Workflow parsed"), Workflow.IsValid());
    const TSharedPtr<FJsonValue> WorkflowValue = MakeShared<FJsonValueObject>(Workflow);
    TestTrue(TEXT("Placeholder found"), UEAssist::Json::ContainsPlaceholder(WorkflowValue, TEXT("prompt")));

    TMap<FString, FString> Texts;
    Texts.Add(TEXT("prompt"), TEXT("forêt"));
    TMap<FString, double> Numbers;
    Numbers.Add(TEXT("seed"), 42.0);
    const TSharedPtr<FJsonObject> Result = UEAssist::Json::SubstitutePlaceholders(WorkflowValue, Texts, Numbers)->AsObject();
    const TSharedPtr<FJsonValue> Seed = UEAssist::Json::GetPath(Result, TEXT("3.inputs.seed"));
    TestTrue(TEXT("Seed became a number"), Seed.IsValid() && Seed->Type == EJson::Number && Seed->AsNumber() == 42.0);
    TestEqual(TEXT("Prompt injected"), UEAssist::Json::GetPathString(Result, TEXT("3.inputs.text")), FString(TEXT("a forêt b")));

    TestEqual(TEXT("Balanced object extraction"), UEAssist::Json::ExtractObjectText(TEXT("texte {\"a\":\"}\"} fin")), FString(TEXT("{\"a\":\"}\"}")));
    TestEqual(TEXT("API error message"), UEAssist::Json::DescribeApiError(TEXT("{\"type\":\"error\",\"error\":{\"type\":\"authentication_error\",\"message\":\"invalid x-api-key\"}}")), FString(TEXT("invalid x-api-key")));
    const TSharedPtr<FJsonObject> Array = UEAssist::Json::Parse(TEXT("{\"data\":[{\"url\":\"u0\"}],\"content\":{\"video_url\":\"v\"}}"));
    TestEqual(TEXT("Array index path"), UEAssist::Json::GetPathString(Array, TEXT("data.0.url")), FString(TEXT("u0")));
    TestEqual(TEXT("Nested path"), UEAssist::Json::GetPathString(Array, TEXT("content.video_url")), FString(TEXT("v")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistPlacementTest, "UEAssist.Tools.Placement", TestFlags)
bool FUEAssistPlacementTest::RunTest(const FString& Parameters)
{
    const TArray<FVector2D> First = UEAssist::Placement::ScatterInDisc(50, 1000.0, 50.0, 7);
    const TArray<FVector2D> Second = UEAssist::Placement::ScatterInDisc(50, 1000.0, 50.0, 7);
    TestEqual(TEXT("Deterministic count"), First.Num(), Second.Num());
    TestTrue(TEXT("Same seed, same layout"), First == Second);
    bool bInside = true;
    bool bSpaced = true;
    for (int32 A = 0; A < First.Num(); ++A)
    {
        bInside &= First[A].Size() <= 1000.0 + KINDA_SMALL_NUMBER;
        for (int32 B = A + 1; B < First.Num(); ++B)
        {
            bSpaced &= FVector2D::Distance(First[A], First[B]) >= 50.0 - KINDA_SMALL_NUMBER;
        }
    }
    TestTrue(TEXT("Inside the disc"), bInside);
    TestTrue(TEXT("Minimum spacing respected"), bSpaced);

    const TArray<FVector2D> Grid = UEAssist::Placement::Grid(2, 3, 100.0);
    FVector2D Sum = FVector2D::ZeroVector;
    for (const FVector2D& Point : Grid)
    {
        Sum += Point;
    }
    TestEqual(TEXT("Grid size"), Grid.Num(), 6);
    TestTrue(TEXT("Grid centred"), Sum.IsNearlyZero());
    return true;
}

namespace
{
    struct FIntegrationState
    {
        TSharedPtr<FUEAssistResourceGovernor> Governor;
        TSharedPtr<FLocalLlamaServer> Server;
        TSharedPtr<FProviderRegistry> Providers;
        TSharedPtr<FUEAssistToolRegistry> Tools;
        TSharedPtr<FAgentOrchestrator> Orchestrator;
        FUEAssistTaskResult PlanResult;
        FUEAssistTaskResult TextResult;
        bool bPlanDone = false;
        bool bTextStarted = false;
        bool bTextDone = false;
        double Start = 0.0;
        FString OldExe;
        FString OldModel;
        FString OldCoder;
        int32 OldPort = 0;

        void Cleanup()
        {
            if (Server.IsValid())
            {
                Server->Stop(TEXT("Fin du test d'intégration."));
            }
            UUEAssistSettings* Settings = GetMutableDefault<UUEAssistSettings>();
            Settings->LlamaServerPath.FilePath = OldExe;
            Settings->MainModelPath.FilePath = OldModel;
            Settings->CoderModelPath.FilePath = OldCoder;
            Settings->ServerPort = OldPort;
        }
    };
}

// Optional end-to-end run through the real code path (server launch, tuning, streaming, JSON plan, validation).
// Set UE_ASSIST_TEST_GGUF (model) to enable it; UE_ASSIST_TEST_LLAMA_SERVER (llama-server.exe) is optional:
// empty, the llama.cpp shipped with the plugin is used.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistLocalIntegrationTest, "UEAssist.Integration.LocalServer", TestFlags)
bool FUEAssistLocalIntegrationTest::RunTest(const FString& Parameters)
{
    const FString Exe = FPlatformMisc::GetEnvironmentVariable(TEXT("UE_ASSIST_TEST_LLAMA_SERVER"));
    const FString Model = FPlatformMisc::GetEnvironmentVariable(TEXT("UE_ASSIST_TEST_GGUF"));
    if (Model.IsEmpty() || !FPaths::FileExists(Model) || (!Exe.IsEmpty() && !FPaths::FileExists(Exe)))
    {
        AddInfo(TEXT("UE_ASSIST_TEST_GGUF non défini (ou UE_ASSIST_TEST_LLAMA_SERVER introuvable) : test ignoré."));
        return true;
    }

    UUEAssistSettings* Settings = GetMutableDefault<UUEAssistSettings>();
    const TSharedRef<FIntegrationState> State = MakeShared<FIntegrationState>();
    State->OldExe = Settings->LlamaServerPath.FilePath;
    State->OldModel = Settings->MainModelPath.FilePath;
    State->OldCoder = Settings->CoderModelPath.FilePath;
    State->OldPort = Settings->ServerPort;
    Settings->LlamaServerPath.FilePath = Exe;
    Settings->MainModelPath.FilePath = Model;
    Settings->CoderModelPath.FilePath.Reset();
    Settings->ServerPort = 8095;

    State->Governor = MakeShared<FUEAssistResourceGovernor>();
    State->Server = MakeShared<FLocalLlamaServer>();
    State->Providers = MakeShared<FProviderRegistry>();
    State->Providers->Initialize(State->Server.ToSharedRef(), State->Governor.ToSharedRef());
    State->Tools = MakeShared<FUEAssistToolRegistry>();
    State->Orchestrator = MakeShared<FAgentOrchestrator>();
    State->Orchestrator->Initialize(State->Providers.ToSharedRef(), State->Tools, nullptr, FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("UE_ASSIST"), TEXT("tests"), TEXT("task_state_integration.json")));
    State->Start = FPlatformTime::Seconds();

    FUEAssistTaskSpec PlanSpec;
    PlanSpec.Prompt = TEXT("Crée un sol de 20 m sur 20 m, une grille de 2 x 3 cubes espacés de 3 m et un éclairage de coucher de soleil.");
    PlanSpec.WorkType = EUEAssistWorkType::UnrealActions;
    State->Orchestrator->RunTask(PlanSpec, nullptr, nullptr, [State](const FUEAssistTaskResult& Result)
    {
        State->PlanResult = Result;
        State->bPlanDone = true;
    });

    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]() -> bool
    {
        if (FPlatformTime::Seconds() - State->Start > 900.0)
        {
            AddError(TEXT("Test d'intégration : délai de 900 s dépassé."));
            State->Cleanup();
            return true;
        }
        if (!State->bPlanDone)
        {
            return false;
        }
        if (!State->bTextStarted)
        {
            State->bTextStarted = true;
            FUEAssistTaskSpec TextSpec;
            TextSpec.Prompt = TEXT("En une phrase, à quoi sert un fichier Build.cs dans un module Unreal ?");
            TextSpec.Route = EUEAssistRoute::Coder;
            State->Orchestrator->RunTask(TextSpec, nullptr, nullptr, [State](const FUEAssistTaskResult& Result)
            {
                State->TextResult = Result;
                State->bTextDone = true;
            });
            return false;
        }
        if (!State->bTextDone)
        {
            return false;
        }

        const FUEAssistResponse& Plan = State->PlanResult.Response;
        AddInfo(FString::Printf(TEXT("Serveur : %s | chargé en %.1f s | %s"), *State->Server->DescribeStatus(), State->Server->GetStatus().LastLoadSeconds,
            *FString::Join(State->Server->GetStatus().Tuning.Reasons, TEXT(" "))));
        AddInfo(FString::Printf(TEXT("Plan : succès=%s en %.1f s, %.1f tok/s, erreur=%s"), Plan.bSuccess ? TEXT("oui") : TEXT("non"), Plan.DurationSeconds, Plan.TokensPerSecond, *Plan.Error));
        TestTrue(TEXT("Plan request succeeded"), Plan.bSuccess);
        if (State->PlanResult.Plan.IsValid())
        {
            AddInfo(State->Tools->DescribePlan(*State->PlanResult.Plan));
        }
        TestTrue(TEXT("Plan parsed"), State->PlanResult.Plan.IsValid());
        TestTrue(FString::Printf(TEXT("Plan valid (%s)"), *State->PlanResult.PlanError), State->PlanResult.PlanError.IsEmpty());

        const FUEAssistResponse& Text = State->TextResult.Response;
        AddInfo(FString::Printf(TEXT("Texte : succès=%s en %.1f s, %.1f tok/s : %s %s"), Text.bSuccess ? TEXT("oui") : TEXT("non"), Text.DurationSeconds, Text.TokensPerSecond, *Text.Text, *Text.Error));
        TestTrue(TEXT("Text request succeeded"), Text.bSuccess);
        TestTrue(TEXT("Non-empty French answer"), !Text.Text.IsEmpty());

        State->Cleanup();
        return true;
    }));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistProviderTemplateTest, "UEAssist.Media.ProviderTemplates", TestFlags)
bool FUEAssistProviderTemplateTest::RunTest(const FString& Parameters)
{
    const TSharedRef<FOnlineMediaJobProvider> Provider = MakeShared<FOnlineMediaJobProvider>();
    Provider->ReloadDefinitions();
    const FUEAssistMediaProviderDef* Seedance = Provider->Find(TEXT("seedance-video"));
    if (TestNotNull(TEXT("Seedance template bundled with the plugin"), Seedance))
    {
        TestEqual(TEXT("Video provider"), Seedance->Kind, FString(TEXT("video")));
        TestEqual(TEXT("Imported as media source"), Seedance->ImportAs, FString(TEXT("media_source")));
        TestFalse(TEXT("Key comes from the environment or the vault"), Seedance->ApiKeyName.IsEmpty());
    }

    FUEAssistMediaProviderDef Broken;
    FString Error;
    TestFalse(TEXT("Incomplete definition rejected"), FOnlineMediaJobProvider::ParseDefinition(TEXT("{\"id\":\"x\",\"kind\":\"video\"}"), Broken, Error));
    return true;
}

#endif
