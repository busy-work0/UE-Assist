#include "AI/AgentOrchestrator.h"
#include "AI/CapabilityRouter.h"
#include "AI/LocalLlamaServer.h"
#include "AI/ProviderRegistry.h"
#include "AI/UEAssistLlamaBuilds.h"
#include "Core/UEAssistAttachments.h"
#include "Core/UEAssistJson.h"
#include "Core/UEAssistProcess.h"
#include "Core/UEAssistTuning.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Media/LocalImageGenerator.h"
#include "Media/OnlineMediaJobProvider.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Runtime/UEAssistConfirm.h"
#include "Runtime/UEAssistProjectMemory.h"
#include "Runtime/UEAssistResourceGovernor.h"
#include "Runtime/UEAssistTaskStore.h"
#include "Tests/AutomationCommon.h"
#include "Tools/UEAssistToolRegistry.h"
#include "UEAssistSettings.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
    constexpr EAutomationTestFlags ChatTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter;

    FString ChatTestDir(const TCHAR* Name)
    {
        return FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("UE_ASSIST"), TEXT("tests"), TEXT("chat"), Name));
    }

    const TArray<TSharedPtr<FJsonValue>>* ContentArray(const TSharedPtr<FJsonValue>& Message)
    {
        const TArray<TSharedPtr<FJsonValue>>* Parts = nullptr;
        return Message->AsObject()->TryGetArrayField(TEXT("content"), Parts) ? Parts : nullptr;
    }
}

// Attachments: text inlined, images and PDF as base64, unsupported types and missing files refused.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistAttachmentsTest, "UEAssist.Chat.Attachments", ChatTestFlags)
bool FUEAssistAttachmentsTest::RunTest(const FString& Parameters)
{
    const FString Dir = ChatTestDir(TEXT("attachments"));
    IFileManager::Get().MakeDirectory(*Dir, true);
    const FString TextFile = FPaths::Combine(Dir, TEXT("notes.md"));
    const FString ImageFile = FPaths::Combine(Dir, TEXT("ref.png"));
    const FString PdfFile = FPaths::Combine(Dir, TEXT("doc.pdf"));
    const FString ExeFile = FPaths::Combine(Dir, TEXT("tool.exe"));
    FFileHelper::SaveStringToFile(TEXT("Le château a 4 tours."), *TextFile, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
    const TArray<uint8> Bytes = { 0x89, 0x50, 0x4E, 0x47, 1, 2, 3 };
    FFileHelper::SaveArrayToFile(Bytes, *ImageFile);
    FFileHelper::SaveArrayToFile(Bytes, *PdfFile);
    FFileHelper::SaveArrayToFile(Bytes, *ExeFile);

    FUEAssistAttachment Text;
    FUEAssistAttachment Image;
    FUEAssistAttachment Pdf;
    FUEAssistAttachment Exe;
    FString Error;
    TestTrue(TEXT("Text file loaded"), UEAssist::Attachments::Load(TextFile, Text, Error));
    TestEqual(TEXT("Text kind"), Text.Kind, EUEAssistAttachmentKind::Text);
    TestTrue(TEXT("UTF-8 text kept"), Text.Text.Contains(TEXT("château")));
    TestTrue(TEXT("Image loaded"), UEAssist::Attachments::Load(ImageFile, Image, Error));
    TestEqual(TEXT("Image mime"), Image.MimeType, FString(TEXT("image/png")));
    TestTrue(TEXT("Image base64"), !Image.Base64.IsEmpty() && Image.Text.IsEmpty());
    TestTrue(TEXT("PDF loaded"), UEAssist::Attachments::Load(PdfFile, Pdf, Error));
    TestEqual(TEXT("PDF kind"), Pdf.Kind, EUEAssistAttachmentKind::Pdf);
    TestFalse(TEXT("Executable refused"), UEAssist::Attachments::Load(ExeFile, Exe, Error));
    TestFalse(TEXT("Missing file refused"), UEAssist::Attachments::Load(FPaths::Combine(Dir, TEXT("absent.txt")), Exe, Error));

    const FString Composed = UEAssist::Attachments::ComposeUserText(TEXT("Décris le château."), { Text, Image });
    TestTrue(TEXT("Text attachment inlined"), Composed.Contains(TEXT("[Attached file: notes.md]")) && Composed.Contains(TEXT("4 tours")));
    TestTrue(TEXT("Image named"), Composed.Contains(TEXT("[Attached: ref.png]")));

    // Chat Completions: plain string without images, parts with an image, history before the message.
    FUEAssistRequest Request;
    Request.SystemInstruction = TEXT("system");
    Request.Prompt = TEXT("Et maintenant ?");
    FUEAssistTurn Turn;
    Turn.User = TEXT("Bonjour");
    Turn.Assistant = TEXT("Salut");
    Request.History.Add(Turn);
    TArray<TSharedPtr<FJsonValue>> Messages = UEAssist::Attachments::BuildOpenAIMessages(Request, false);
    TestEqual(TEXT("system + history (2) + message"), Messages.Num(), 4);
    TestEqual(TEXT("History assistant role"), Messages[2]->AsObject()->GetStringField(TEXT("role")), FString(TEXT("assistant")));
    TestEqual(TEXT("Text-only content is a string"), Messages[3]->AsObject()->GetStringField(TEXT("content")), FString(TEXT("Et maintenant ?")));

    Request.Attachments = { Image, Pdf };
    Messages = UEAssist::Attachments::BuildOpenAIMessages(Request, false);
    const TArray<TSharedPtr<FJsonValue>>* Parts = ContentArray(Messages.Last());
    TestTrue(TEXT("Text + image parts (PDF not sent without bAllowPdf)"), Parts && Parts->Num() == 2);
    if (Parts && Parts->Num() == 2)
    {
        TestEqual(TEXT("Image part"), (*Parts)[1]->AsObject()->GetStringField(TEXT("type")), FString(TEXT("image_url")));
        TestTrue(TEXT("Data URI"), (*Parts)[1]->AsObject()->GetObjectField(TEXT("image_url"))->GetStringField(TEXT("url")).StartsWith(TEXT("data:image/png;base64,")));
    }
    Messages = UEAssist::Attachments::BuildOpenAIMessages(Request, true);
    Parts = ContentArray(Messages.Last());
    TestTrue(TEXT("PDF file part for the official OpenAI API"), Parts && Parts->Num() == 3 && (*Parts)[2]->AsObject()->GetStringField(TEXT("type")) == TEXT("file"));

    // Anthropic: image and document blocks first, text last; no system message in the list.
    Messages = UEAssist::Attachments::BuildAnthropicMessages(Request);
    TestEqual(TEXT("Anthropic: history (2) + message"), Messages.Num(), 3);
    Parts = ContentArray(Messages.Last());
    TestTrue(TEXT("Image, document, text"), Parts && Parts->Num() == 3
        && (*Parts)[0]->AsObject()->GetStringField(TEXT("type")) == TEXT("image")
        && (*Parts)[1]->AsObject()->GetStringField(TEXT("type")) == TEXT("document")
        && (*Parts)[2]->AsObject()->GetStringField(TEXT("type")) == TEXT("text"));
    TestTrue(TEXT("Request reports its image"), Request.HasAttachmentOfKind(EUEAssistAttachmentKind::Image));

    IFileManager::Get().DeleteDirectory(*Dir, false, true);
    return true;
}

// The oldest exchanges go first when the history does not fit.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistHistoryTrimTest, "UEAssist.Chat.HistoryTrim", ChatTestFlags)
bool FUEAssistHistoryTrimTest::RunTest(const FString& Parameters)
{
    TArray<FUEAssistTurn> History;
    for (int32 Index = 0; Index < 5; ++Index)
    {
        FUEAssistTurn Turn;
        Turn.User = FString::Printf(TEXT("question %d"), Index);
        Turn.Assistant = FString::ChrN(90, TEXT('x'));
        History.Add(Turn);
    }
    const int32 OneTurn = UEAssist::Attachments::EstimateChars(History[0]);
    TestEqual(TEXT("Nothing dropped when it fits"), UEAssist::Attachments::TrimHistory(History, OneTurn * 5), 0);
    TestEqual(TEXT("Two oldest dropped"), UEAssist::Attachments::TrimHistory(History, OneTurn * 3), 2);
    TestEqual(TEXT("Three turns left"), History.Num(), 3);
    TestEqual(TEXT("Newest kept"), History.Last().User, FString(TEXT("question 4")));
    TestEqual(TEXT("Everything dropped with no budget"), UEAssist::Attachments::TrimHistory(History, 0), 3);
    return true;
}

// Conversation, attachments and answer survive the task store round trip; old files without them still load.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistChatRecordTest, "UEAssist.Chat.TaskRecord", ChatTestFlags)
bool FUEAssistChatRecordTest::RunTest(const FString& Parameters)
{
    FUEAssistTaskRecord Record;
    Record.Id = TEXT("UEA-0042");
    Record.Prompt = TEXT("Explique le Nanite");
    Record.ConversationId = TEXT("conv-1");
    Record.Attachments = { TEXT("C:/refs/a.png"), TEXT("C:/refs/b.md") };
    Record.Answer = TEXT("Nanite est...");
    Record.Status = EUEAssistTaskStatus::Done;
    FUEAssistTaskRecord Loaded;
    TestTrue(TEXT("Parsed"), FUEAssistTaskRecord::FromJson(Record.ToJson(), Loaded));
    TestEqual(TEXT("Conversation"), Loaded.ConversationId, Record.ConversationId);
    TestTrue(TEXT("Attachments"), Loaded.Attachments == Record.Attachments);
    TestEqual(TEXT("Answer"), Loaded.Answer, Record.Answer);

    FUEAssistTaskRecord Old;
    TestTrue(TEXT("0.5 record without the new fields"), FUEAssistTaskRecord::FromJson(UEAssist::Json::Parse(TEXT("{\"task_id\":\"UEA-0001\",\"goal\":\"x\",\"status\":\"done\"}")), Old));
    TestTrue(TEXT("Defaults"), Old.ConversationId.IsEmpty() && Old.Attachments.IsEmpty() && Old.Answer.IsEmpty());
    return true;
}

// PAUSE keeps queued tasks waiting; REPRENDRE releases the queue. Conversations list their tasks in order.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistPauseTest, "UEAssist.Chat.PauseAndConversation", ChatTestFlags)
bool FUEAssistPauseTest::RunTest(const FString& Parameters)
{
    const TSharedRef<FUEAssistResourceGovernor> Governor = MakeShared<FUEAssistResourceGovernor>();
    const TSharedRef<FLocalLlamaServer> Server = MakeShared<FLocalLlamaServer>();
    const TSharedRef<FProviderRegistry> Providers = MakeShared<FProviderRegistry>();
    Providers->Initialize(Server, Governor);
    const TSharedRef<FAgentOrchestrator> Orchestrator = MakeShared<FAgentOrchestrator>();
    const FString StorePath = ChatTestDir(TEXT("task_state_pause.json"));
    IFileManager::Get().Delete(*StorePath, false, true, true);
    Orchestrator->Initialize(Providers, MakeShared<FUEAssistToolRegistry>(), nullptr, StorePath);

    Orchestrator->SetPaused(true);
    FString Reason;
    TestTrue(TEXT("Paused by the user"), Orchestrator->IsQueuePaused(&Reason) && Orchestrator->IsPausedByUser());
    TestTrue(TEXT("Reason names the button"), Reason.Contains(TEXT("PAUSE")));

    FUEAssistTaskSpec Spec;
    Spec.Prompt = TEXT("premier message");
    Spec.ConversationId = TEXT("conv-test");
    Spec.Attachments = { TEXT("C:/refs/a.png") };
    const FString First = Orchestrator->Submit(Spec);
    Spec.Prompt = TEXT("autre conversation");
    Spec.ConversationId = TEXT("conv-other");
    Orchestrator->Submit(Spec);
    Spec.Prompt = TEXT("second message");
    Spec.ConversationId = TEXT("conv-test");
    const FString Second = Orchestrator->Submit(Spec);
    TestEqual(TEXT("Queued tasks wait"), Orchestrator->CountQueued(), 3);
    TestTrue(TEXT("Conversation tasks in order"), Orchestrator->GetConversationTasks(TEXT("conv-test")) == TArray<FString>({ First, Second }));
    const FUEAssistTaskRecord* Record = Orchestrator->GetStore().Find(First);
    TestTrue(TEXT("Attachments stored with the task"), Record && Record->Attachments.Num() == 1);

    // Remove the tasks while paused: nothing may start a model in a unit test.
    for (const FString& Id : Orchestrator->GetStore().FindIdsWithStatus(EUEAssistTaskStatus::Queued))
    {
        Orchestrator->CancelQueued(Id);
    }
    Orchestrator->SetPaused(false);
    TestFalse(TEXT("Resumed"), Orchestrator->IsQueuePaused());
    Orchestrator->Shutdown();
    Providers->Shutdown();
    IFileManager::Get().Delete(*StorePath, false, true, true);
    return true;
}

// Vision projector: found next to the model, matched by name, passed with --mmproj and kept out of the layer budget.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistVisionTest, "UEAssist.Vision.Projector", ChatTestFlags)
bool FUEAssistVisionTest::RunTest(const FString& Parameters)
{
    using namespace UEAssist::LlamaBuilds;
    const FString Model = TEXT("D:/AI/Qwen3.8-27B-Instruct-IQ3_M.gguf");
    TestEqual(TEXT("Single projector taken"), PickProjector(Model, { TEXT("D:/AI/mmproj-F16.gguf") }), FString(TEXT("D:/AI/mmproj-F16.gguf")));
    TestEqual(TEXT("Matching name wins"), PickProjector(Model, { TEXT("D:/AI/mmproj-gemma-3-12b-f16.gguf"), TEXT("D:/AI/mmproj-Qwen3.8-27B-Instruct-BF16.gguf") }),
        FString(TEXT("D:/AI/mmproj-Qwen3.8-27B-Instruct-BF16.gguf")));
    TestTrue(TEXT("No match among several"), PickProjector(TEXT("D:/AI/Mistral-7B.gguf"), { TEXT("D:/AI/mmproj-gemma.gguf"), TEXT("D:/AI/mmproj-qwen.gguf") }).IsEmpty());
    TestTrue(TEXT("Projector file recognised"), IsProjectorFile(TEXT("D:/AI/mmproj-model-f16.gguf")) && !IsProjectorFile(Model));

    const FString Dir = ChatTestDir(TEXT("vision"));
    IFileManager::Get().MakeDirectory(*Dir, true);
    const FString LocalModel = FPaths::Combine(Dir, TEXT("gemma-3-4b-it-Q4_K_M.gguf"));
    const FString LocalProjector = FPaths::Combine(Dir, TEXT("mmproj-gemma-3-4b-it-f16.gguf"));
    FFileHelper::SaveStringToFile(TEXT("x"), *LocalModel);
    FFileHelper::SaveStringToFile(TEXT("x"), *LocalProjector);
    TestEqual(TEXT("Found next to the model"), FindProjector(LocalModel, FString()), LocalProjector);
    TestTrue(TEXT("Explicit missing file: none"), FindProjector(LocalModel, FPaths::Combine(Dir, TEXT("absent.gguf"))).IsEmpty());
    TestTrue(TEXT("A projector is not a chat model"), FindProjector(LocalProjector, FString()).IsEmpty());
    IFileManager::Get().DeleteDirectory(*Dir, false, true);

    FUEAssistTuning Tuning;
    Tuning.ContextSize = 4096;
    Tuning.Threads = 4;
    FUEAssistServerCaps Caps;
    const FString Args = UEAssist::Tuning::BuildServerArguments(Tuning, Caps, Model, 8089, FString(), false, TEXT("D:/AI/mmproj.gguf"));
    TestTrue(TEXT("--mmproj passed"), Args.Contains(TEXT("--mmproj \"D:/AI/mmproj.gguf\"")));
    TestTrue(TEXT("Caps read --mmproj"), UEAssist::Tuning::ParseHelp(TEXT("--port N\n--host H\n--mmproj FILE  path to a multimodal projector")).bMmproj);

    FUEAssistTuningInput Input;
    Input.Model.bValid = true;
    Input.Model.BlockCount = 40;
    Input.Model.FileSize = 41LL * 100 * 1024 * 1024;
    Input.Model.HeadCountKv = 8;
    Input.Model.KeyLength = 128;
    Input.Model.ValueLength = 128;
    Input.bHasGpu = true;
    Input.Gpu.FreeMiB = 6000;
    Input.MarginGB = 1.0f;
    const int32 Without = UEAssist::Tuning::Compute(Input).EstimatedGpuLayers;
    Input.ExtraGpuMiB = 900;
    const int32 With = UEAssist::Tuning::Compute(Input).EstimatedGpuLayers;
    TestTrue(FString::Printf(TEXT("Projector takes layers away (%d -> %d)"), Without, With), With < Without);
    return true;
}

// Clear messages for known load failures; parameter count from labels and file names.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistLoadFailureTest, "UEAssist.Tuning.LoadFailureAndSize", ChatTestFlags)
bool FUEAssistLoadFailureTest::RunTest(const FString& Parameters)
{
    using namespace UEAssist::Tuning;
    const FString Arch = DescribeLoadFailure(TEXT("llama_model_load: error loading model: error loading model architecture: unknown model architecture: 'qwen9'"));
    TestTrue(TEXT("Unknown architecture explained"), Arch.Contains(TEXT("qwen9")) && Arch.Contains(TEXT("Mettre à jour llama.cpp")));
    TestTrue(TEXT("Truncated file explained"), DescribeLoadFailure(TEXT("tensor 'blk.3.ffn' data is not within the file bounds")).Contains(TEXT("incomplet")));
    TestTrue(TEXT("Projector failure explained"), DescribeLoadFailure(TEXT("mtmd_init_from_file: error: failed to load multimodal model")).Contains(TEXT("mmproj")));
    TestTrue(TEXT("Nothing for a normal log"), DescribeLoadFailure(TEXT("server is listening on http://127.0.0.1:8089")).IsEmpty());

    TestEqual(TEXT("Size label"), ParseBillions(TEXT("9B")), 9.0);
    TestEqual(TEXT("Decimal in a file name"), ParseBillions(TEXT("Qwen3-0.6B-Q4_K_M")), 0.6);
    TestEqual(TEXT("MoE total size"), ParseBillions(TEXT("Qwen3-30B-A3B-Q4_K_M")), 30.0);
    TestEqual(TEXT("Experts"), ParseBillions(TEXT("Mixtral-8x7B-v0.1")), 56.0);
    TestEqual(TEXT("Unknown"), ParseBillions(TEXT("my-model-q4")), 0.0);
    return true;
}

// stable-diffusion.cpp command line, GPU choice and progress parsing.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistLocalImageTest, "UEAssist.LocalImage.Arguments", ChatTestFlags)
bool FUEAssistLocalImageTest::RunTest(const FString& Parameters)
{
    FUEAssistImageSettings Settings;
    Settings.Model = TEXT("D:/SD/sd_turbo.safetensors");
    Settings.Width = 520;
    Settings.Height = 512;
    Settings.Steps = 4;
    Settings.CfgScale = 1.0f;
    Settings.NegativePrompt = TEXT("flou");
    Settings.bOffloadToCpu = true;
    FString Args = FLocalImageGenerator::BuildArguments(Settings, TEXT("un \"château\"\nau soleil"), 7, TEXT("C:/out/a.png"), TEXT("vulkan1"));
    TestTrue(TEXT("Full model"), Args.Contains(TEXT("-m \"D:/SD/sd_turbo.safetensors\"")));
    TestTrue(TEXT("Prompt quoted without inner quotes or line breaks"), Args.Contains(TEXT("-p \"un 'château' au soleil\"")));
    TestTrue(TEXT("Width rounded to a multiple of 64"), Args.Contains(TEXT("-W 512 -H 512")));
    TestTrue(TEXT("Steps, CFG, seed"), Args.Contains(TEXT("--steps 4 --cfg-scale 1.00 -s 7")));
    TestTrue(TEXT("Negative prompt, offload, backend, output"), Args.Contains(TEXT("-n \"flou\"")) && Args.Contains(TEXT("--offload-to-cpu"))
        && Args.Contains(TEXT("--backend \"vulkan1\"")) && Args.EndsWith(TEXT("-o \"C:/out/a.png\"")));

    Settings.DiffusionModel = TEXT("D:/SD/flux1-schnell-q4.gguf");
    Settings.Vae = TEXT("D:/SD/ae.safetensors");
    Settings.ClipL = TEXT("D:/SD/clip_l.safetensors");
    Settings.T5 = TEXT("D:/SD/t5xxl_q4.gguf");
    Args = FLocalImageGenerator::BuildArguments(Settings, TEXT("x"), 1, TEXT("C:/out/b.png"), FString());
    TestTrue(TEXT("Separate diffusion model wins"), Args.Contains(TEXT("--diffusion-model \"D:/SD/flux1-schnell-q4.gguf\"")) && !Args.Contains(TEXT(" -m "), ESearchCase::CaseSensitive));
    TestTrue(TEXT("VAE and encoders"), Args.Contains(TEXT("--vae \"D:/SD/ae.safetensors\"")) && Args.Contains(TEXT("--clip_l")) && Args.Contains(TEXT("--t5xxl")));
    TestFalse(TEXT("No backend when not needed"), Args.Contains(TEXT("--backend")));

    // Output of sd-cli --list-devices on a laptop: the integrated GPU is listed first.
    TestEqual(TEXT("Dedicated GPU chosen"), FLocalImageGenerator::PickBackend(TEXT("load_backend: loaded CPU backend from ggml-cpu.dll\nVulkan0\tIntel(R) UHD Graphics\nVulkan1\tNVIDIA GeForce RTX 3050 6GB Laptop GPU\nCPU\t13th Gen Intel(R) Core(TM) i7-13620H\n")),
        FString(TEXT("vulkan1")));
    TestTrue(TEXT("Single GPU: automatic"), FLocalImageGenerator::PickBackend(TEXT("CUDA0\tNVIDIA GeForce RTX 4070\nCPU\tAMD Ryzen 7\n")).IsEmpty());

    int32 Step = 0;
    int32 Total = 0;
    TestTrue(TEXT("Progress parsed"), FLocalImageGenerator::ParseProgress(TEXT("  |=====>     | 3/20 - 1.20s/it\r  |==========>| 7/20 - 1.18s/it"), Step, Total));
    TestTrue(TEXT("Last progress mark"), Step == 7 && Total == 20);
    TestFalse(TEXT("No progress yet"), FLocalImageGenerator::ParseProgress(TEXT("loading model..."), Step, Total));

    TestEqual(TEXT("Argument quoting"), UEAssist::Process::QuoteArgument(TEXT("C:\\dir\\")), FString(TEXT("\"C:\\dir\"")));
    return true;
}

// Speed estimate from the GPU / RAM / disk split, and the "slow but allowed" flag.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistSpeedEstimateTest, "UEAssist.Tuning.SpeedEstimate", ChatTestFlags)
bool FUEAssistSpeedEstimateTest::RunTest(const FString& Parameters)
{
    using namespace UEAssist::Tuning;
    FUEAssistGgufInfo Dense;
    // Measured on the reference laptop: 27B IQ3_M, 1.8 GB on the GPU and 10.1 GB in RAM -> 1.0 to 1.2 tokens/s.
    const double Big = EstimateTokensPerSecond(Dense, 1.8 * 1024, 10.1 * 1024, 0.0);
    TestTrue(FString::Printf(TEXT("27B partly offloaded: %.2f tok/s"), Big), Big > 0.8 && Big < 2.5);
    const double Small = EstimateTokensPerSecond(Dense, 4.5 * 1024, 0.0, 0.0);
    TestTrue(FString::Printf(TEXT("Small model fully on the GPU is fast: %.1f tok/s"), Small), Small > 20.0);
    const double Disk = EstimateTokensPerSecond(Dense, 0.0, 4.0 * 1024, 4.0 * 1024);
    TestTrue(TEXT("Reading from the disk is much slower"), Disk < 0.3);
    FUEAssistGgufInfo Moe;
    Moe.ExpertCount = 128;
    Moe.ExpertUsedCount = 8;
    TestTrue(TEXT("MoE reads only the active experts"), EstimateTokensPerSecond(Moe, 0.0, 16 * 1024, 0.0) > 3.0 * EstimateTokensPerSecond(Dense, 0.0, 16 * 1024, 0.0));

    TestEqual(TEXT("Seconds"), FormatDuration(45.0), FString(TEXT("45 s")));
    TestEqual(TEXT("Minutes"), FormatDuration(210.0), FString(TEXT("3 min 30 s")));
    TestEqual(TEXT("Hours"), FormatDuration(3900.0), FString(TEXT("1 h 05 min")));

    // 12 GB model, 6 GB GPU with 5 GB free, 4 GB of free RAM: part of it comes from the disk; slow, never refused.
    FUEAssistTuningInput Input;
    Input.Model.bValid = true;
    Input.Model.BlockCount = 64;
    Input.Model.FileSize = 12LL * 1024 * 1024 * 1024;
    Input.Model.HeadCountKv = 8;
    Input.Model.KeyLength = 128;
    Input.Model.ValueLength = 128;
    Input.bHasGpu = true;
    Input.Gpu.FreeMiB = 5000;
    Input.MarginGB = 1.5f;
    Input.FreeRamMiB = 4096;
    FUEAssistTuning T = Compute(Input);
    TestTrue(FString::Printf(TEXT("Disk share computed (%.0f MiB)"), T.DiskMiB), T.DiskMiB > 4000.0);
    TestTrue(TEXT("Marked slow"), T.bSlow);
    TestTrue(TEXT("Advice explains the disk reading and the speed"), T.Advice.Contains(TEXT("disque")) && T.Advice.Contains(TEXT("tokens/s")));
    TestTrue(TEXT("The GPU layers are still used"), T.EstimatedGpuLayers > 0);

    Input.FreeRamMiB = 32768;
    Input.Model.FileSize = 3LL * 1024 * 1024 * 1024;
    T = Compute(Input);
    TestFalse(TEXT("Small model that fits is not slow"), T.bSlow);
    TestEqual(TEXT("Nothing from the disk"), T.DiskMiB, 0.0);
    return true;
}

// Local images: memory levels used after an out-of-memory failure.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistImageMemoryLevelsTest, "UEAssist.LocalImage.MemoryLevels", ChatTestFlags)
bool FUEAssistImageMemoryLevelsTest::RunTest(const FString& Parameters)
{
    FUEAssistImageSettings Settings;
    Settings.Model = TEXT("D:/SD/model.gguf");
    FString Args = FLocalImageGenerator::BuildArguments(Settings, TEXT("x"), 1, TEXT("C:/o.png"), TEXT("vulkan1"));
    TestFalse(TEXT("Level 0: weights on the GPU"), Args.Contains(TEXT("--offload-to-cpu")));
    Settings.MemoryLevel = 1;
    Args = FLocalImageGenerator::BuildArguments(Settings, TEXT("x"), 1, TEXT("C:/o.png"), TEXT("vulkan1"));
    TestTrue(TEXT("Level 1: weights in RAM"), Args.Contains(TEXT("--offload-to-cpu")) && Args.Contains(TEXT("--backend \"vulkan1\"")));
    Settings.MemoryLevel = 2;
    Args = FLocalImageGenerator::BuildArguments(Settings, TEXT("x"), 1, TEXT("C:/o.png"), TEXT("vulkan1"));
    TestTrue(TEXT("Level 2: encoders and VAE on the CPU"), Args.Contains(TEXT("--backend \"clip=cpu,vae=cpu,diffusion=vulkan1\"")));
    Settings.MemoryLevel = 3;
    Args = FLocalImageGenerator::BuildArguments(Settings, TEXT("x"), 1, TEXT("C:/o.png"), TEXT("vulkan1"));
    TestTrue(TEXT("Level 3: everything on the CPU"), Args.Contains(TEXT("--backend \"cpu\"")));
    return true;
}

// Images: local when stable-diffusion.cpp is not set up gives a clear reason; video and 3D stay online.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistLocalImageRouteTest, "UEAssist.Router.LocalImage", ChatTestFlags)
bool FUEAssistLocalImageRouteTest::RunTest(const FString& Parameters)
{
    UUEAssistSettings* Settings = GetMutableDefault<UUEAssistSettings>();
    const FFilePath SavedModel = Settings->ImageModelPath;
    const FFilePath SavedDiffusion = Settings->ImageDiffusionModelPath;
    Settings->ImageModelPath.FilePath.Reset();
    Settings->ImageDiffusionModelPath.FilePath.Reset();

    const TSharedRef<FUEAssistResourceGovernor> Governor = MakeShared<FUEAssistResourceGovernor>();
    const TSharedRef<FLocalLlamaServer> Server = MakeShared<FLocalLlamaServer>();
    FProviderRegistry Providers;
    Providers.Initialize(Server, Governor);
    const TSharedRef<FLocalImageGenerator> LocalImage = MakeShared<FLocalImageGenerator>();
    const FCapabilityRouter Router;

    FUEAssistTaskSpec Spec;
    Spec.Prompt = TEXT("une texture de pierre");
    Spec.Engine = EUEAssistEngine::Local;
    Spec.WorkType = EUEAssistWorkType::Image;
    FUEAssistRouteDecision Decision = Router.Resolve(Spec, Providers, nullptr, &LocalImage.Get());
    TestEqual(TEXT("Not set up: no route"), Decision.Kind, EUEAssistRouteKind::None);
    TestTrue(TEXT("Reason explains the setup"), Decision.Reason.Contains(TEXT("Get-StableDiffusionCpp")) || Decision.Reason.Contains(TEXT("modèle image")));

    Spec.WorkType = EUEAssistWorkType::Video;
    Decision = Router.Resolve(Spec, Providers, nullptr, &LocalImage.Get());
    TestTrue(TEXT("Video stays online"), Decision.Kind == EUEAssistRouteKind::None && Decision.Reason.Contains(TEXT("En ligne")));

    Providers.Shutdown();
    Settings->ImageModelPath = SavedModel;
    Settings->ImageDiffusionModelPath = SavedDiffusion;
    return true;
}

namespace
{
    struct FLocalChatState
    {
        TSharedPtr<FUEAssistResourceGovernor> Governor;
        TSharedPtr<FLocalLlamaServer> Server;
        TSharedPtr<FProviderRegistry> Providers;
        TSharedPtr<FAgentOrchestrator> Orchestrator;
        FString StorePath;
        FString ImagePath;
        FString OldExe;
        FString OldModel;
        FString OldCoder;
        int32 OldPort = 0;
        bool bOldVision = true;
        int32 Step = 0;
        FString Current;
        double Start = 0.0;
        TArray<FString> Report;

        void Cleanup()
        {
            if (Orchestrator.IsValid())
            {
                Orchestrator->Shutdown();
            }
            if (Server.IsValid())
            {
                Server->Stop(TEXT("Fin du test de chat local."));
            }
            if (Providers.IsValid())
            {
                Providers->Shutdown();
            }
            UUEAssistSettings* Settings = GetMutableDefault<UUEAssistSettings>();
            Settings->LlamaServerPath.FilePath = OldExe;
            Settings->MainModelPath.FilePath = OldModel;
            Settings->CoderModelPath.FilePath = OldCoder;
            Settings->ServerPort = OldPort;
            Settings->bEnableVision = bOldVision;
            IFileManager::Get().Delete(*StorePath, false, true, true);
            IFileManager::Get().Delete(*ImagePath, false, true, true);
        }
    };
}

// Real local model: a two-turn conversation (the model must remember a word from the first message), then an image
// joined to the chat (read through the vision projector when the model folder has one).
// Set UE_ASSIST_TEST_GGUF to enable it (Tools/run_tests.ps1 -Model ...).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistLocalChatVisionTest, "UEAssist.Integration.LocalChatVision", ChatTestFlags)
bool FUEAssistLocalChatVisionTest::RunTest(const FString& Parameters)
{
    const FString Exe = FPlatformMisc::GetEnvironmentVariable(TEXT("UE_ASSIST_TEST_LLAMA_SERVER"));
    const FString Model = FPlatformMisc::GetEnvironmentVariable(TEXT("UE_ASSIST_TEST_GGUF"));
    if (Model.IsEmpty() || !FPaths::FileExists(Model))
    {
        AddInfo(TEXT("UE_ASSIST_TEST_GGUF non défini : test ignoré."));
        return true;
    }
    UUEAssistSettings* Settings = GetMutableDefault<UUEAssistSettings>();
    const TSharedRef<FLocalChatState> State = MakeShared<FLocalChatState>();
    State->OldExe = Settings->LlamaServerPath.FilePath;
    State->OldModel = Settings->MainModelPath.FilePath;
    State->OldCoder = Settings->CoderModelPath.FilePath;
    State->OldPort = Settings->ServerPort;
    State->bOldVision = Settings->bEnableVision;
    Settings->LlamaServerPath.FilePath = Exe;
    Settings->MainModelPath.FilePath = Model;
    Settings->CoderModelPath.FilePath.Reset();
    Settings->ServerPort = 8096;
    Settings->bEnableVision = true;

    // 64x64 red square.
    static const uint8 RedPng[] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x40, 0x00, 0x00, 0x00, 0x40,
        0x08, 0x02, 0x00, 0x00, 0x00, 0x25, 0x0B, 0xE6, 0x89, 0x00, 0x00, 0x00, 0x4F, 0x49, 0x44, 0x41, 0x54, 0x78, 0xDA, 0xED, 0xCF, 0x41, 0x09, 0x00,
        0x00, 0x08, 0x04, 0xB0, 0x8B, 0x70, 0xFD, 0x53, 0x19, 0xC9, 0x08, 0xBE, 0x85, 0xC1, 0x0A, 0x2C, 0xD3, 0xBE, 0x16, 0x01, 0x01, 0x01, 0x01, 0x01,
        0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
        0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x81, 0xCB, 0x02, 0x66, 0x4F, 0x00, 0xE2,
        0xBA, 0x53, 0x55, 0x7F, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82 };
    State->ImagePath = ChatTestDir(TEXT("red_square.png"));
    FFileHelper::SaveArrayToFile(TArrayView<const uint8>(RedPng, UE_ARRAY_COUNT(RedPng)), *State->ImagePath);
    const bool bVisionModel = !UEAssist::LlamaBuilds::FindProjector(Model, Settings->VisionProjectorPath.FilePath).IsEmpty();

    State->Governor = MakeShared<FUEAssistResourceGovernor>();
    State->Server = MakeShared<FLocalLlamaServer>();
    State->Providers = MakeShared<FProviderRegistry>();
    State->Providers->Initialize(State->Server.ToSharedRef(), State->Governor.ToSharedRef());
    State->Orchestrator = MakeShared<FAgentOrchestrator>();
    State->StorePath = ChatTestDir(TEXT("task_state_local_chat.json"));
    IFileManager::Get().Delete(*State->StorePath, false, true, true);
    State->Orchestrator->Initialize(State->Providers.ToSharedRef(), MakeShared<FUEAssistToolRegistry>(), nullptr, State->StorePath);
    State->Start = FPlatformTime::Seconds();

    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, bVisionModel]() -> bool
    {
        if (FPlatformTime::Seconds() - State->Start > 2400.0)
        {
            AddError(TEXT("Chat local : délai de 2400 s dépassé."));
            State->Cleanup();
            return true;
        }
        const int32 Steps = bVisionModel ? 3 : 2;
        if (State->Step >= Steps)
        {
            AddInfo(TEXT("Serveur : ") + State->Server->DescribeStatus());
            AddInfo(FString::Join(State->Server->GetStatus().Tuning.Reasons, TEXT(" ")));
            for (const FString& Line : State->Report)
            {
                AddInfo(Line);
            }
            TestEqual(TEXT("Vision projector loaded when the model has one"), State->Server->GetStatus().bVision, bVisionModel);
            if (!bVisionModel)
            {
                AddInfo(TEXT("Pas de mmproj à côté du modèle : étape image sautée."));
            }
            State->Cleanup();
            return true;
        }
        if (State->Current.IsEmpty())
        {
            FUEAssistTaskSpec Spec;
            Spec.WorkType = EUEAssistWorkType::TextCode;
            Spec.Route = EUEAssistRoute::Director;
            Spec.ConversationId = TEXT("local-chat-test");
            if (State->Step == 0)
            {
                Spec.Prompt = TEXT("Retiens ce mot de code : tournesol. Réponds seulement « noté ».");
            }
            else if (State->Step == 1)
            {
                Spec.Prompt = TEXT("Quel était le mot de code que je t'ai donné ? Réponds avec ce seul mot.");
            }
            else
            {
                Spec.Prompt = TEXT("De quelle couleur est l'image jointe ? Réponds avec un seul mot en français.");
                Spec.Attachments.Add(State->ImagePath);
            }
            State->Current = State->Orchestrator->Submit(Spec);
            return false;
        }
        const FUEAssistTaskRecord* Record = State->Orchestrator->GetStore().Find(State->Current);
        if (!Record || !Record->IsFinished())
        {
            return false;
        }
        const FString Answer = Record->Answer.IsEmpty() ? Record->LastError + Record->ResultSummary : Record->Answer;
        State->Report.Add(FString::Printf(TEXT("Étape %d : %s | %s"), State->Step + 1, FUEAssistTaskStore::StatusLabel(Record->Status), *Answer.Left(400)));
        TestEqual(FString::Printf(TEXT("Step %d done"), State->Step + 1), Record->Status, EUEAssistTaskStatus::Done);
        if (State->Step == 1)
        {
            TestTrue(TEXT("The model remembers the first message"), Answer.Contains(TEXT("tournesol"), ESearchCase::IgnoreCase));
        }
        else if (State->Step == 2)
        {
            TestTrue(TEXT("The model reads the image"), Answer.Contains(TEXT("rouge"), ESearchCase::IgnoreCase) || Answer.Contains(TEXT("red"), ESearchCase::IgnoreCase));
        }
        State->Current.Reset();
        ++State->Step;
        return false;
    }));
    return true;
}

// Real local image: stable-diffusion.cpp with the image model of UE_ASSIST_TEST_IMAGE_MODEL (e.g. SD-Turbo), imported as a
// texture under the sandbox root. Needs Tools/Get-StableDiffusionCpp.ps1 first.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistLocalImageIntegrationTest, "UEAssist.Integration.LocalImage", ChatTestFlags)
bool FUEAssistLocalImageIntegrationTest::RunTest(const FString& Parameters)
{
    const FString ImageModel = FPlatformMisc::GetEnvironmentVariable(TEXT("UE_ASSIST_TEST_IMAGE_MODEL"));
    if (ImageModel.IsEmpty() || !FPaths::FileExists(ImageModel))
    {
        AddInfo(TEXT("UE_ASSIST_TEST_IMAGE_MODEL non défini : test ignoré."));
        return true;
    }
    struct FImageState
    {
        TSharedPtr<FUEAssistResourceGovernor> Governor;
        TSharedPtr<FLocalLlamaServer> Server;
        TSharedPtr<FProviderRegistry> Providers;
        TSharedPtr<FLocalImageGenerator> LocalImage;
        TSharedPtr<FAgentOrchestrator> Orchestrator;
        FString StorePath;
        FString Task;
        double Start = 0.0;
        UUEAssistSettings* Settings = GetMutableDefault<UUEAssistSettings>();
        UUEAssistProjectSettings* Rules = GetMutableDefault<UUEAssistProjectSettings>();
        FFilePath OldModel;
        int32 OldWidth = 0, OldHeight = 0, OldSteps = 0;
        float OldCfg = 0.0f;
        TArray<FString> OldRoots;
        bool bOldConfirm = true;
    };
    const TSharedRef<FImageState> State = MakeShared<FImageState>();
    State->OldModel = State->Settings->ImageModelPath;
    State->OldWidth = State->Settings->ImageWidth;
    State->OldHeight = State->Settings->ImageHeight;
    State->OldSteps = State->Settings->ImageSteps;
    State->OldCfg = State->Settings->ImageCfgScale;
    State->OldRoots = State->Rules->AllowedContentRoots;
    State->bOldConfirm = State->Rules->bConfirmBeforeWrite;
    State->Settings->ImageModelPath.FilePath = ImageModel;
    State->Settings->ImageWidth = 512;
    State->Settings->ImageHeight = 512;
    State->Settings->ImageSteps = 4;
    State->Settings->ImageCfgScale = 1.0f;
    State->Rules->AllowedContentRoots = { TEXT("/Game/UEAssist/AI_Sandbox") };
    UEAssist::SetConfirmOverrideForTests(true);
    FUEAssistProjectMemory::SetRootForTests(ChatTestDir(TEXT("memory")));

    FString Why;
    if (!FLocalImageGenerator::CheckSetup(Why))
    {
        AddError(Why);
    }
    State->Governor = MakeShared<FUEAssistResourceGovernor>();
    State->Server = MakeShared<FLocalLlamaServer>();
    State->Providers = MakeShared<FProviderRegistry>();
    State->Providers->Initialize(State->Server.ToSharedRef(), State->Governor.ToSharedRef());
    State->LocalImage = MakeShared<FLocalImageGenerator>();
    State->LocalImage->Initialize(State->Server, State->Governor);
    State->Orchestrator = MakeShared<FAgentOrchestrator>();
    State->StorePath = ChatTestDir(TEXT("task_state_local_image.json"));
    IFileManager::Get().Delete(*State->StorePath, false, true, true);
    State->Orchestrator->Initialize(State->Providers.ToSharedRef(), MakeShared<FUEAssistToolRegistry>(), nullptr, State->StorePath);
    State->Orchestrator->SetLocalImageGenerator(State->LocalImage);

    FUEAssistTaskSpec Spec;
    Spec.Prompt = TEXT("a mossy stone wall texture, photorealistic");
    Spec.Engine = EUEAssistEngine::Local;
    Spec.WorkType = EUEAssistWorkType::Image;
    State->Task = State->Orchestrator->Submit(Spec);
    State->Start = FPlatformTime::Seconds();

    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]() -> bool
    {
        const FUEAssistTaskRecord* Record = State->Orchestrator->GetStore().Find(State->Task);
        const bool bTimeout = FPlatformTime::Seconds() - State->Start > 1200.0;
        if (Record && !Record->IsFinished() && !bTimeout)
        {
            return false;
        }
        AddInfo(FString::Printf(TEXT("Image locale en %.1f s : %s | %s %s"), FPlatformTime::Seconds() - State->Start,
            Record ? FUEAssistTaskStore::StatusLabel(Record->Status) : TEXT("?"), Record ? *Record->ResultSummary : TEXT(""), Record ? *Record->LastError : TEXT("")));
        TestTrue(TEXT("Image generated and imported"), Record && Record->Status == EUEAssistTaskStatus::Done && Record->ResultSummary.Contains(TEXT("T_AI_")));
        State->Orchestrator->Shutdown();
        State->LocalImage->Shutdown();
        State->Providers->Shutdown();
        State->Settings->ImageModelPath = State->OldModel;
        State->Settings->ImageWidth = State->OldWidth;
        State->Settings->ImageHeight = State->OldHeight;
        State->Settings->ImageSteps = State->OldSteps;
        State->Settings->ImageCfgScale = State->OldCfg;
        State->Rules->AllowedContentRoots = State->OldRoots;
        State->Rules->bConfirmBeforeWrite = State->bOldConfirm;
        UEAssist::SetConfirmOverrideForTests(TOptional<bool>());
        FUEAssistProjectMemory::SetRootForTests(FString());
        IFileManager::Get().DeleteDirectory(*ChatTestDir(TEXT("memory")), false, true);
        IFileManager::Get().Delete(*State->StorePath, false, true, true);
        return true;
    }));
    return true;
}

#endif
