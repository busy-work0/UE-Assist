#include "AI/AgentOrchestrator.h"
#include "AI/LocalLlamaServer.h"
#include "AI/ProviderRegistry.h"
#include "AI/UEAssistAgent.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Misc/Paths.h"
#include "Runtime/UEAssistResourceGovernor.h"
#include "Runtime/UEAssistTaskStore.h"
#include "Tests/AutomationCommon.h"
#include "Core/UEAssistJson.h"
#include "Core/UEAssistReflection.h"
#include "Misc/AutomationTest.h"
#include "Tools/UEAssistAgentTools.h"
#include "Tools/UEAssistToolRegistry.h"
#include "UEAssistSettings.h"
#include "UObject/Package.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
    constexpr EAutomationTestFlags AgentTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter;

    TSharedPtr<FJsonObject> Json(const TCHAR* Text)
    {
        return UEAssist::Json::Parse(Text);
    }
}

// Step schema: one closed variant per tool plus final_answer; the last step allows final_answer only.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistAgentSchemaTest, "UEAssist.Agent.SchemaAndParse", AgentTestFlags)
bool FUEAssistAgentSchemaTest::RunTest(const FString& Parameters)
{
    const FUEAssistAgentTools Tools(MakeShared<FUEAssistToolRegistry>());
    const TArray<FUEAssistAgentToolSpec>& Specs = Tools.GetSpecs();
    TSet<FString> Names;
    for (const FUEAssistAgentToolSpec& Spec : Specs)
    {
        TestFalse(FString::Printf(TEXT("Unique tool name %s"), *Spec.Name), Names.Contains(Spec.Name));
        Names.Add(Spec.Name);
    }
    TestTrue(TEXT("Direct property tool"), Names.Contains(TEXT("set_property")) && Names.Contains(TEXT("get_actor")));
    TestTrue(TEXT("Typed level tools exposed"), Names.Contains(TEXT("place_grid")) && Names.Contains(TEXT("setup_lighting")));

    const TSharedRef<FJsonObject> Schema = UEAssist::Agent::BuildStepSchema(Specs, false);
    const TArray<TSharedPtr<FJsonValue>>& Variants = Schema->GetObjectField(TEXT("properties"))->GetObjectField(TEXT("action"))->GetArrayField(TEXT("anyOf"));
    TestEqual(TEXT("One variant per tool + final_answer"), Variants.Num(), Specs.Num() + 1);
    TestFalse(TEXT("Closed root object"), Schema->GetBoolField(TEXT("additionalProperties")));
    const TSharedRef<FJsonObject> Final = UEAssist::Agent::BuildStepSchema(Specs, true);
    const TArray<TSharedPtr<FJsonValue>>& FinalVariants = Final->GetObjectField(TEXT("properties"))->GetObjectField(TEXT("action"))->GetArrayField(TEXT("anyOf"));
    TestEqual(TEXT("Last step: final_answer only"), FinalVariants.Num(), 1);
    TestTrue(TEXT("Instructions list the tools"), UEAssist::Agent::BuildInstructions(Specs, 10).Contains(TEXT("set_property [writes]")));

    FUEAssistAgentStep Step;
    FString Error;
    TestTrue(TEXT("Step parsed"), UEAssist::Agent::ParseStep(TEXT("{\"thought\":\"look\",\"action\":{\"tool\":\"list_actors\",\"args\":{\"filter\":\"Light\"}}}"), Step, Error));
    TestTrue(TEXT("Tool and args"), Step.Tool == TEXT("list_actors") && Step.Args->GetStringField(TEXT("filter")) == TEXT("Light"));
    TestFalse(TEXT("Missing action refused"), UEAssist::Agent::ParseStep(TEXT("{\"thought\":\"x\"}"), Step, Error));
    TestFalse(TEXT("Not JSON refused"), UEAssist::Agent::ParseStep(TEXT("je vais lister les acteurs"), Step, Error));
    return true;
}

// Water-filling budget with exponential decay, head/tail cut, transcript size.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistAgentBudgetTest, "UEAssist.Agent.Budget", AgentTestFlags)
bool FUEAssistAgentBudgetTest::RunTest(const FString& Parameters)
{
    using namespace UEAssist::Agent;
    TArray<int32> Allocation = AllocateBudget({ 1000, 1000, 1000 }, 1500, 0.5);
    TestTrue(TEXT("Never above the budget"), Allocation[0] + Allocation[1] + Allocation[2] <= 1500);
    TestTrue(TEXT("Newest gets the most"), Allocation[2] > Allocation[1] && Allocation[1] > Allocation[0]);
    TestEqual(TEXT("Weights 1/4, 1/2, 1 (newest = 857)"), Allocation[2], 857);

    Allocation = AllocateBudget({ 1000, 100, 1000 }, 1500, 1.0);
    TestEqual(TEXT("Short observation kept whole"), Allocation[1], 100);
    TestTrue(TEXT("Its unused share goes to the others"), Allocation[0] == 700 && Allocation[2] == 700);
    Allocation = AllocateBudget({ 50, 60 }, 1000, 0.7);
    TestTrue(TEXT("Everything fits: whole"), Allocation[0] == 50 && Allocation[1] == 60);

    const FString Long = FString::ChrN(800, TEXT('a')) + FString::ChrN(800, TEXT('z'));
    const FString Cut = Fit(Long, 400);
    TestTrue(TEXT("Cut to the limit"), Cut.Len() <= 400);
    TestTrue(TEXT("Head, marker and tail"), Cut.StartsWith(TEXT("aaa")) && Cut.EndsWith(TEXT("zzz")) && Cut.Contains(TEXT("characters cut")));
    TestEqual(TEXT("Short text untouched"), Fit(TEXT("abc"), 400), FString(TEXT("abc")));

    TArray<FUEAssistAgentStep> Steps;
    for (int32 Index = 0; Index < 6; ++Index)
    {
        FUEAssistAgentStep Step;
        Step.Thought = TEXT("t");
        Step.Tool = TEXT("list_actors");
        Step.Args = Json(TEXT("{\"filter\":\"x\"}"));
        Step.Observation = FString::ChrN(5000, TEXT('o'));
        Steps.Add(Step);
    }
    const FString Transcript = BuildTranscript(Steps, 8000);
    TestTrue(FString::Printf(TEXT("Transcript fits the budget (%d chars)"), Transcript.Len()), Transcript.Len() <= 8000 + 200);
    TestTrue(TEXT("Every step listed"), Transcript.Contains(TEXT("STEP 1")) && Transcript.Contains(TEXT("STEP 6")));
    return true;
}

// Repeats: same call (any key order, case) is detected; different arguments and earlier failures are not repeats.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistAgentRepeatTest, "UEAssist.Agent.Repeat", AgentTestFlags)
bool FUEAssistAgentRepeatTest::RunTest(const FString& Parameters)
{
    using namespace UEAssist::Agent;
    TArray<FUEAssistAgentStep> Steps;
    FUEAssistAgentStep Done;
    Done.Tool = TEXT("set_property");
    Done.Args = Json(TEXT("{\"actor\":\"Sun\",\"property\":\"LightComponent.Intensity\",\"value\":\"5\"}"));
    Steps.Add(Done);
    FUEAssistAgentStep Failed;
    Failed.Tool = TEXT("get_actor");
    Failed.Args = Json(TEXT("{\"actor\":\"Rock\",\"filter\":\"\"}"));
    Failed.bError = true;
    Steps.Add(Failed);

    TestEqual(TEXT("Same call, other key order and case"), FindRepeat(Steps, TEXT("set_property"), Json(TEXT("{\"value\":\"5\",\"property\":\"lightcomponent.intensity\",\"actor\":\"SUN\"}"))), 0);
    TestEqual(TEXT("Other value is a new call"), FindRepeat(Steps, TEXT("set_property"), Json(TEXT("{\"actor\":\"Sun\",\"property\":\"LightComponent.Intensity\",\"value\":\"10\"}"))), INDEX_NONE);
    TestEqual(TEXT("A failed call may be retried"), FindRepeat(Steps, TEXT("get_actor"), Json(TEXT("{\"actor\":\"Rock\",\"filter\":\"\"}"))), INDEX_NONE);
    TestEqual(TEXT("Identical texts"), Similarity(TEXT("a b c"), TEXT("c b a")), 1.0);
    TestEqual(TEXT("Disjoint texts"), Similarity(TEXT("a b"), TEXT("c d")), 0.0);
    return true;
}

// Properties read and written with Unreal's text format; non-editable and unknown properties refused.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistReflectionTest, "UEAssist.Agent.Reflection", AgentTestFlags)
bool FUEAssistReflectionTest::RunTest(const FString& Parameters)
{
    using namespace UEAssist::Reflection;
    UUEAssistSettings* Object = NewObject<UUEAssistSettings>(GetTransientPackage());
    FPropertyTarget Target;
    FString Error;
    TestTrue(TEXT("Int property found"), ResolveProperty(Object, TEXT("ImageWidth"), Target, Error));
    TestTrue(TEXT("Int set"), SetValueText(Target, TEXT("768"), Error));
    TestEqual(TEXT("Int value"), Object->ImageWidth, 768);
    TestEqual(TEXT("Int read back"), GetValueText(Target), FString(TEXT("768")));

    TestTrue(TEXT("Case-insensitive name"), ResolveProperty(Object, TEXT("benablevision"), Target, Error));
    TestTrue(TEXT("Bool set"), SetValueText(Target, TEXT("False"), Error));
    TestFalse(TEXT("Bool value"), Object->bEnableVision);

    TestTrue(TEXT("Struct property"), ResolveProperty(Object, TEXT("ImageModelPath"), Target, Error));
    TestTrue(TEXT("Struct set"), SetValueText(Target, TEXT("(FilePath=\"D:/SD/model.gguf\")"), Error));
    TestEqual(TEXT("Struct value"), Object->ImageModelPath.FilePath, FString(TEXT("D:/SD/model.gguf")));

    TestTrue(TEXT("Enum property"), ResolveProperty(Object, TEXT("PerformanceProfile"), Target, Error));
    TestTrue(FString::Printf(TEXT("Enum set by name (%s)"), *Error), SetValueText(Target, TEXT("Fast"), Error));
    TestEqual(TEXT("Enum value"), Object->PerformanceProfile, EUEAssistPerformanceProfile::Fast);

    TestFalse(TEXT("Unknown property refused"), ResolveProperty(Object, TEXT("NoSuchProperty"), Target, Error));
    TestFalse(TEXT("Non-editable property refused"), ResolveProperty(Object, TEXT("RecentModelPaths"), Target, Error));
    const TArray<FString> Lines = DescribeProperties(Object, 10, TEXT("ImageWidth"));
    TestTrue(TEXT("Described with type and value"), Lines.Num() == 1 && Lines[0].Contains(TEXT("ImageWidth (int32) = 768")));
    return true;
}

// Safety of the agent tools: project-only file reads, blocked console commands, level writes outside the allowed roots.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistAgentToolsSafetyTest, "UEAssist.Agent.ToolsSafety", AgentTestFlags)
bool FUEAssistAgentToolsSafetyTest::RunTest(const FString& Parameters)
{
    FString Error;
    TestTrue(TEXT("Parent folder refused"), FUEAssistAgentTools::ResolveReadablePath(TEXT("../Other/secret.txt"), Error).IsEmpty());
    TestTrue(TEXT("Drive letter refused"), FUEAssistAgentTools::ResolveReadablePath(TEXT("C:/Windows/win.ini"), Error).IsEmpty());
    TestTrue(TEXT("Saved refused"), FUEAssistAgentTools::ResolveReadablePath(TEXT("Saved/Config/x.ini"), Error).IsEmpty());
    TestTrue(TEXT("Nested build output refused"), FUEAssistAgentTools::ResolveReadablePath(TEXT("Plugins/X/Binaries/Win64/a.dll"), Error).IsEmpty());
    TestFalse(TEXT("Source allowed"), FUEAssistAgentTools::ResolveReadablePath(TEXT("Source/Game/A.h"), Error).IsEmpty());

    TestTrue(TEXT("quit blocked"), FUEAssistAgentTools::IsBlockedConsoleCommand(TEXT("QUIT")));
    TestTrue(TEXT("map travel blocked"), FUEAssistAgentTools::IsBlockedConsoleCommand(TEXT("open /Game/Maps/Other")));
    TestTrue(TEXT("chaining blocked"), FUEAssistAgentTools::IsBlockedConsoleCommand(TEXT("stat fps | quit")));
    TestFalse(TEXT("stat allowed"), FUEAssistAgentTools::IsBlockedConsoleCommand(TEXT("stat fps")));
    TestFalse(TEXT("cvar allowed"), FUEAssistAgentTools::IsBlockedConsoleCommand(TEXT("r.ScreenPercentage 75")));

    FUEAssistAgentTools Tools(MakeShared<FUEAssistToolRegistry>());
    bool bError = false;
    const FString Level = Tools.Execute(TEXT("get_level_info"), MakeShared<FJsonObject>(), bError);
    TestTrue(TEXT("Level info read"), !bError && !Level.IsEmpty());
    const FString Actors = Tools.Execute(TEXT("list_actors"), Json(TEXT("{\"filter\":\"\"}")), bError);
    TestTrue(TEXT("Actors listed"), !bError && Actors.Contains(TEXT("actor(s)")));
    Tools.Execute(TEXT("no_such_tool"), MakeShared<FJsonObject>(), bError);
    TestTrue(TEXT("Unknown tool is an error"), bError);

    // The automation map is not inside the allowed roots: a write must be refused before anything changes.
    UUEAssistProjectSettings* Rules = GetMutableDefault<UUEAssistProjectSettings>();
    const TArray<FString> Roots = Rules->AllowedContentRoots;
    Rules->AllowedContentRoots = { TEXT("/Game/UEAssist/AI_Sandbox") };
    const FString Refused = Tools.Execute(TEXT("set_property"), Json(TEXT("{\"actor\":\"Anything\",\"property\":\"bHidden\",\"value\":\"True\"}")), bError);
    TestTrue(FString::Printf(TEXT("Write outside the allowed roots refused (%s)"), *Refused), bError);
    Rules->AllowedContentRoots = Roots;
    return true;
}

// Real local model as an agent (UE_ASSIST_TEST_GGUF): a read-only task that needs several tool calls on the open level.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistLocalAgentTest, "UEAssist.Integration.LocalAgent", AgentTestFlags)
bool FUEAssistLocalAgentTest::RunTest(const FString& Parameters)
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
        TSharedPtr<FAgentOrchestrator> Orchestrator;
        FString StorePath;
        FString Task;
        double Start = 0.0;
        FString OldModel;
        int32 OldPort = 0;
    };
    UUEAssistSettings* Settings = GetMutableDefault<UUEAssistSettings>();
    const TSharedRef<FState> State = MakeShared<FState>();
    State->OldModel = Settings->MainModelPath.FilePath;
    State->OldPort = Settings->ServerPort;
    Settings->MainModelPath.FilePath = Model;
    Settings->ServerPort = 8097;
    State->Governor = MakeShared<FUEAssistResourceGovernor>();
    State->Server = MakeShared<FLocalLlamaServer>();
    State->Providers = MakeShared<FProviderRegistry>();
    State->Providers->Initialize(State->Server.ToSharedRef(), State->Governor.ToSharedRef());
    State->Orchestrator = MakeShared<FAgentOrchestrator>();
    State->StorePath = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("UE_ASSIST"), TEXT("tests"), TEXT("task_state_local_agent.json"));
    IFileManager::Get().Delete(*State->StorePath, false, true, true);
    State->Orchestrator->Initialize(State->Providers.ToSharedRef(), MakeShared<FUEAssistToolRegistry>(), nullptr, State->StorePath);

    FUEAssistTaskSpec Spec;
    Spec.Prompt = TEXT("Trouve les lumières directionnelles du niveau et donne l'intensité de la première. Réponds en une phrase.");
    Spec.WorkType = EUEAssistWorkType::Agent;
    State->Task = State->Orchestrator->Submit(Spec);
    State->Start = FPlatformTime::Seconds();

    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, Settings]() -> bool
    {
        const FUEAssistTaskRecord* Record = State->Orchestrator->GetStore().Find(State->Task);
        if (Record && !Record->IsFinished() && FPlatformTime::Seconds() - State->Start < 3000.0)
        {
            return false;
        }
        AddInfo(FString::Printf(TEXT("Agent en %.0f s : %s | %s %s"), FPlatformTime::Seconds() - State->Start, Record ? FUEAssistTaskStore::StatusLabel(Record->Status) : TEXT("?"),
            Record ? *Record->Answer : TEXT(""), Record ? *Record->LastError : TEXT("")));
        TestTrue(TEXT("Agent finished with an answer"), Record && Record->Status == EUEAssistTaskStatus::Done && !Record->Answer.IsEmpty());
        State->Orchestrator->Shutdown();
        State->Server->Stop(TEXT("Fin du test agent."));
        State->Providers->Shutdown();
        Settings->MainModelPath.FilePath = State->OldModel;
        Settings->ServerPort = State->OldPort;
        IFileManager::Get().Delete(*State->StorePath, false, true, true);
        return true;
    }));
    return true;
}

#endif
