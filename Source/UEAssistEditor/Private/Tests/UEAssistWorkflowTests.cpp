// Tests of the v0.5 workflow: rules, task queue, proposals, file changes, correction loops, 3D, toolset bridge.
// Model-backed tests are gated by environment variables so a normal run needs no model and no network.

#include "AI/AgentOrchestrator.h"
#include "AI/CapabilityRouter.h"
#include "AI/UEAssistBuild.h"
#include "AI/UEAssistProposal.h"
#include "AI/UEAssistPython.h"
#include "AI/LocalLlamaServer.h"
#include "AI/ProviderRegistry.h"
#include "Core/UEAssistDiagnostics.h"
#include "Core/UEAssistDiff.h"
#include "Core/UEAssistJson.h"
#include "Extension/UEAssistExtension.h"
#include "Features/IModularFeatures.h"
#include "UEAssistEditorModule.h"
#include "UEAssistSettings.h"
#include "UObject/Package.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "Integration/UEAssistToolsetBridge.h"
#include "Media/OnlineMediaJobProvider.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Runtime/UEAssistCapabilityStats.h"
#include "Runtime/UEAssistConfirm.h"
#include "Runtime/UEAssistFileChanges.h"
#include "Runtime/UEAssistProjectMemory.h"
#include "Runtime/UEAssistResourceGovernor.h"
#include "Runtime/UEAssistTaskStore.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/MemoryWriter.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"
#include "Tests/AutomationCommon.h"
#include "Tools/UEAssistToolRegistry.h"
#include "UI/SUEAssistPanel.h"
#include "UI/SUEAssistWizard.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
    constexpr EAutomationTestFlags WorkflowTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter;

    FString TestDir(const TCHAR* Name)
    {
        return FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("UE_ASSIST"), TEXT("tests"), Name));
    }

    // Restores every setting a test touches, whatever the outcome.
    struct FSettingsGuard
    {
        UUEAssistSettings* Settings = GetMutableDefault<UUEAssistSettings>();
        UUEAssistProjectSettings* Rules = GetMutableDefault<UUEAssistProjectSettings>();
        TArray<uint8> SettingsBackup;
        TArray<uint8> RulesBackup;

        static void Copy(UObject* Object, TArray<uint8>& Bytes, bool bSave)
        {
            if (bSave)
            {
                FMemoryWriter Writer(Bytes);
                FObjectAndNameAsStringProxyArchive Archive(Writer, false);
                Archive.ArNoDelta = true;
                Object->Serialize(Archive);
            }
            else
            {
                FMemoryReader Reader(Bytes);
                FObjectAndNameAsStringProxyArchive Archive(Reader, false);
                Archive.ArNoDelta = true;
                Object->Serialize(Archive);
            }
        }

        FSettingsGuard()
        {
            Copy(Settings, SettingsBackup, true);
            Copy(Rules, RulesBackup, true);
        }

        void Restore()
        {
            Copy(Settings, SettingsBackup, false);
            Copy(Rules, RulesBackup, false);
            UEAssist::SetConfirmOverrideForTests(TOptional<bool>());
        }
    };

    FUEAssistProposal PythonProposal(const FString& Script)
    {
        FUEAssistProposal Proposal;
        Proposal.Kind = EUEAssistProposalKind::PythonScript;
        Proposal.Summary = TEXT("Script de test");
        Proposal.Script = Script;
        return Proposal;
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistDiffTest, "UEAssist.Core.Diff", WorkflowTestFlags)
bool FUEAssistDiffTest::RunTest(const FString& Parameters)
{
    UEAssist::Diff::FStats Stats;
    const FString Diff = UEAssist::Diff::Unified(TEXT("a\nb\nc\n"), TEXT("a\nB\nc\nd\n"), TEXT("Source/Test/A.cpp"), &Stats);
    TestEqual(TEXT("Added lines"), Stats.Added, 2);
    TestEqual(TEXT("Removed lines"), Stats.Removed, 1);
    TestTrue(TEXT("Unified header"), Diff.Contains(TEXT("+++ b/Source/Test/A.cpp")) && Diff.Contains(TEXT("@@")));
    TestTrue(TEXT("Changed line shown"), Diff.Contains(TEXT("-b")) && Diff.Contains(TEXT("+B")));
    TestTrue(TEXT("Identical files give no diff"), UEAssist::Diff::Unified(TEXT("x\n"), TEXT("x\n"), TEXT("A.cpp")).IsEmpty());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistDiagnosticsTest, "UEAssist.Core.Diagnostics", WorkflowTestFlags)
bool FUEAssistDiagnosticsTest::RunTest(const FString& Parameters)
{
    const FString Log = TEXT(
        "[2/4] Compile [x64] UEAssistProbe.cpp\n"
        "C:\\Proj\\Source\\Test\\UEAssistProbe.cpp(6): error C2065: 'MissingOffset': undeclared identifier\n"
        "C:\\Proj\\Source\\Test\\Other.h(10,5): warning C4996: 'Old': deprecated\n"
        "Module.Test.cpp.obj : error LNK2019: unresolved external symbol Foo\n"
        "C:\\Proj\\Source\\Test\\Actor.h(12): Error: Missing GENERATED_BODY\n");
    const TArray<FUEAssistDiagnostic> Diagnostics = UEAssist::Diagnostics::Parse(Log);
    TestEqual(TEXT("Four diagnostics"), Diagnostics.Num(), 4);
    TestEqual(TEXT("Three errors"), UEAssist::Diagnostics::CountErrors(Diagnostics), 3);
    if (Diagnostics.Num() > 0)
    {
        TestEqual(TEXT("Line number"), Diagnostics[0].Line, 6);
        TestEqual(TEXT("Error code"), Diagnostics[0].Code, FString(TEXT("C2065")));
    }
    const FString Formatted = UEAssist::Diagnostics::Format(Diagnostics);
    TestTrue(TEXT("Errors listed before warnings"), Formatted.Find(TEXT("C2065")) < Formatted.Find(TEXT("C4996")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistPresetTest, "UEAssist.Rules.Presets", WorkflowTestFlags)
bool FUEAssistPresetTest::RunTest(const FString& Parameters)
{
    UUEAssistProjectSettings* Rules = NewObject<UUEAssistProjectSettings>();
    Rules->ApplyPreset(EUEAssistRulePreset::Prudent);
    TestTrue(TEXT("Prudent confirms writes"), Rules->bConfirmBeforeWrite);
    TestFalse(TEXT("Prudent: no deletion"), Rules->bAllowDeletion);
    TestFalse(TEXT("Prudent: no Python"), Rules->bAllowPythonScripts);
    TestFalse(TEXT("Prudent: no C++"), Rules->bAllowCodeChanges);
    Rules->ApplyPreset(EUEAssistRulePreset::Standard);
    TestTrue(TEXT("Standard allows code"), Rules->bAllowCodeChanges && Rules->bAllowPythonScripts);
    TestTrue(TEXT("Standard confirms"), Rules->bConfirmBeforeWrite && Rules->bConfirmCompile);
    Rules->ApplyPreset(EUEAssistRulePreset::Libre);
    TestFalse(TEXT("Libre: fewer confirmations"), Rules->bConfirmBeforeWrite);
    TestEqual(TEXT("Preset remembered"), Rules->RulePreset, EUEAssistRulePreset::Libre);
    TestFalse(TEXT("Online stays opt-in"), Rules->bAllowOnlineProviders);

    // A hard rule forbidding deletion is enforced by validation, whatever the model proposes.
    FSettingsGuard Guard;
    Guard.Rules->bAllowDeletion = false;
    const FUEAssistToolRegistry Registry;
    FUEAssistActionPlan Plan;
    FString Error;
    FUEAssistToolRegistry::ParsePlan(TEXT("{\"summary\":\"\",\"actions\":[{\"tool\":\"clear_ai_actors\",\"args\":{}}]}"), Plan, Error);
    TestFalse(TEXT("Deletion refused by the rules"), Registry.ValidatePlan(Plan, Error));
    FUEAssistToolRegistry::ParsePlan(TEXT("{\"summary\":\"\",\"actions\":[{\"tool\":\"create_floor\",\"args\":{\"size_x\":1000,\"size_y\":1000}},{\"tool\":\"create_sandbox_level\",\"args\":{}}]}"), Plan, Error);
    TestFalse(TEXT("Sandbox level must come first"), Registry.ValidatePlan(Plan, Error));
    Guard.Restore();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistTaskStoreTest, "UEAssist.Tasks.Store", WorkflowTestFlags)
bool FUEAssistTaskStoreTest::RunTest(const FString& Parameters)
{
    const FString Path = TestDir(TEXT("task_state_store.json"));
    IFileManager::Get().Delete(*Path, false, true, true);

    FUEAssistTaskStore Store;
    Store.SetPathForTests(Path);
    Store.Load();
    const FString First = Store.Create(TEXT("Premier"), EUEAssistEngine::Local, EUEAssistWorkType::PythonScript, EUEAssistRoute::Auto, false).Id;
    const FString Second = Store.Create(TEXT("Second"), EUEAssistEngine::Auto, EUEAssistWorkType::CppCode, EUEAssistRoute::Coder, true).Id;
    TestEqual(TEXT("Readable ids"), First, FString(TEXT("UEA-0001")));
    Store.SetStatus(First, EUEAssistTaskStatus::Running);
    FUEAssistTaskRecord* Record = Store.Find(Second);
    Record->Attempts = 2;
    Record->bCorrectionPending = true;
    Record->TouchedFiles = { TEXT("Source/Test/A.cpp") };
    Record->Proposal = PythonProposal(TEXT("print('ok')")).ToJson();
    Store.SetStatus(Second, EUEAssistTaskStatus::Queued, TEXT("ok"));

    FUEAssistTaskStore Reloaded;
    Reloaded.SetPathForTests(Path);
    Reloaded.Load();
    TestEqual(TEXT("Two tasks"), Reloaded.GetAll().Num(), 2);
    TestEqual(TEXT("Running becomes interrupted after a restart"), Reloaded.Find(First)->Status, EUEAssistTaskStatus::Interrupted);
    const FUEAssistTaskRecord* Loaded = Reloaded.Find(Second);
    TestTrue(TEXT("Fields kept"), Loaded && Loaded->Attempts == 2 && Loaded->bCorrectionPending && Loaded->bPlanOnly
        && Loaded->Engine == EUEAssistEngine::Auto && Loaded->WorkType == EUEAssistWorkType::CppCode && Loaded->TouchedFiles.Num() == 1);
    FUEAssistProposal Proposal;
    TestTrue(TEXT("Proposal kept"), Loaded && FUEAssistProposal::FromJson(Loaded->Proposal, Proposal) && Proposal.Script == TEXT("print('ok')"));
    TestEqual(TEXT("Queue order"), Reloaded.NextQueued() ? Reloaded.NextQueued()->Id : FString(), Second);
    TestEqual(TEXT("Numbering continues"), Reloaded.Create(TEXT("3"), EUEAssistEngine::Local, EUEAssistWorkType::TextCode, EUEAssistRoute::Auto, false).Id, FString(TEXT("UEA-0003")));
    IFileManager::Get().Delete(*Path, false, true, true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistCapabilityTest, "UEAssist.Tasks.Capability", WorkflowTestFlags)
bool FUEAssistCapabilityTest::RunTest(const FString& Parameters)
{
    FUEAssistCapabilityEntry Empty;
    TestEqual(TEXT("No data: neutral score"), Empty.Score(), 0.5);
    FUEAssistCapabilityEntry Local;
    Local.Runs = 2;
    Local.Succeeded = 0;
    FUEAssistCapabilityEntry Online;
    Online.Runs = 5;
    Online.Succeeded = 5;
    TestEqual(TEXT("Local stays the default before 3 runs"), FUEAssistCapabilityStats::ChooseEngine(Local, Online), EUEAssistEngine::Local);
    Local.Runs = 6;
    Local.Succeeded = 2;
    TestEqual(TEXT("Online when clearly better"), FUEAssistCapabilityStats::ChooseEngine(Local, Online), EUEAssistEngine::Online);
    Local.Succeeded = 6;
    TestEqual(TEXT("Local when as good"), FUEAssistCapabilityStats::ChooseEngine(Local, Online), EUEAssistEngine::Local);
    TestEqual(TEXT("Explicit engine kept"), FCapabilityRouter::ResolveEngine(EUEAssistEngine::Online, EUEAssistWorkType::PythonScript, TEXT("local"), TEXT("x")), EUEAssistEngine::Online);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistProposalTest, "UEAssist.Proposal.Json", WorkflowTestFlags)
bool FUEAssistProposalTest::RunTest(const FString& Parameters)
{
    FUEAssistProposal Code;
    Code.Kind = EUEAssistProposalKind::CodeChange;
    Code.Summary = TEXT("Ajoute une fonction");
    Code.Diff = TEXT("+++ Source/Test/A.cpp");
    Code.Attempt = 2;
    Code.ReviewNotes = TEXT("ok");
    FUEAssistFileChange File;
    File.Path = TEXT("Source/Test/A.cpp");
    File.NewContent = TEXT("int32 A() { return 1; }");
    Code.Files.Add(File);

    FUEAssistProposal Copy;
    TestTrue(TEXT("Code proposal round trip"), FUEAssistProposal::FromJson(Code.ToJson(), Copy));
    TestTrue(TEXT("Fields"), Copy.Kind == EUEAssistProposalKind::CodeChange && Copy.Attempt == 2 && Copy.Diff == Code.Diff
        && Copy.Files.Num() == 1 && Copy.Files[0].NewContent == File.NewContent);

    FUEAssistProposal Plan;
    Plan.Kind = EUEAssistProposalKind::ActionPlan;
    Plan.Plan = MakeShared<FUEAssistActionPlan>();
    FString Error;
    FUEAssistToolRegistry::ParsePlan(TEXT("{\"summary\":\"s\",\"actions\":[{\"tool\":\"setup_lighting\",\"args\":{\"preset\":\"night\"}}]}"), *Plan.Plan, Error);
    TestTrue(TEXT("Plan round trip"), FUEAssistProposal::FromJson(Plan.ToJson(), Copy) && Copy.Plan.IsValid() && Copy.Plan->Actions.Num() == 1
        && Copy.Plan->Actions[0].Args->GetStringField(TEXT("preset")) == TEXT("night"));
    TestFalse(TEXT("Unknown kind rejected"), FUEAssistProposal::FromJson(UEAssist::Json::Parse(TEXT("{\"kind\":\"??\"}")), Copy));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistPathRulesTest, "UEAssist.Files.PathRules", WorkflowTestFlags)
bool FUEAssistPathRulesTest::RunTest(const FString& Parameters)
{
    const TArray<FString> Allowed = { TEXT("Source") };
    FString Relative;
    FString Error;
    TestTrue(TEXT("Backslashes and ./ normalized"), UEAssist::Files::ValidatePath(TEXT(".\\Source\\Test\\A.cpp"), Allowed, Relative, Error) && Relative == TEXT("Source/Test/A.cpp"));
    TestFalse(TEXT("Parent directory"), UEAssist::Files::ValidatePath(TEXT("Source/../Config/DefaultEngine.ini"), Allowed, Relative, Error));
    TestFalse(TEXT("Absolute path"), UEAssist::Files::ValidatePath(TEXT("C:/Windows/evil.cpp"), Allowed, Relative, Error));
    TestFalse(TEXT("Build rules stay critical"), UEAssist::Files::ValidatePath(TEXT("Source/Test/Test.Build.cs"), Allowed, Relative, Error));
    TestFalse(TEXT("Project file"), UEAssist::Files::ValidatePath(TEXT("Test.uproject"), Allowed, Relative, Error));
    TestFalse(TEXT("Intermediate"), UEAssist::Files::ValidatePath(TEXT("Source/Intermediate/A.cpp"), Allowed, Relative, Error));
    TestFalse(TEXT("Outside allowed dirs"), UEAssist::Files::ValidatePath(TEXT("Plugins/X/Source/A.cpp"), Allowed, Relative, Error));
    TestTrue(TEXT("Header allowed"), UEAssist::Files::ValidatePath(TEXT("Source/Test/Public/A.h"), Allowed, Relative, Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistBackupTest, "UEAssist.Files.BackupRollback", WorkflowTestFlags)
bool FUEAssistBackupTest::RunTest(const FString& Parameters)
{
    const FString Base = TestDir(TEXT("files_project"));
    const FString Backups = TestDir(TEXT("files_backups"));
    IFileManager::Get().DeleteDirectory(*Base, false, true);
    IFileManager::Get().DeleteDirectory(*Backups, false, true);
    FFileHelper::SaveStringToFile(TEXT("original"), *FPaths::Combine(Base, TEXT("Source/Test/A.cpp")));

    TArray<FUEAssistFileChange> Files;
    FUEAssistFileChange Changed;
    Changed.Path = TEXT("Source/Test/A.cpp");
    Changed.NewContent = TEXT("modified");
    Files.Add(Changed);
    FUEAssistFileChange Created;
    Created.Path = TEXT("Source/Test/B.h");
    Created.NewContent = TEXT("#pragma once");
    Files.Add(Created);
    UEAssist::Files::LoadCurrent(Base, Files);
    TestTrue(TEXT("Existing file detected"), Files[0].bExisted && Files[0].OldContent == TEXT("original") && !Files[1].bExisted);
    TestTrue(TEXT("Diff marks new and modified files"), UEAssist::Files::BuildDiff(Files).Contains(TEXT("[nouveau] Source/Test/B.h")));
    TestFalse(TEXT("Only existing .cpp: false with a new header"), UEAssist::Files::OnlyExistingImplementationFiles(Files));

    FString Error;
    TestTrue(TEXT("Applied"), UEAssist::Files::Apply(Base, Backups, TEXT("UEA-9999"), Files, Error));
    FString Content;
    FFileHelper::LoadFileToString(Content, *FPaths::Combine(Base, TEXT("Source/Test/A.cpp")));
    TestEqual(TEXT("New content written"), Content, FString(TEXT("modified")));

    // A second attempt must not overwrite the original backup.
    Files[0].NewContent = TEXT("second attempt");
    TestTrue(TEXT("Second attempt applied"), UEAssist::Files::Apply(Base, Backups, TEXT("UEA-9999"), Files, Error));
    FString Message;
    TestTrue(TEXT("Rolled back"), UEAssist::Files::Rollback(Base, Backups, TEXT("UEA-9999"), Message));
    FFileHelper::LoadFileToString(Content, *FPaths::Combine(Base, TEXT("Source/Test/A.cpp")));
    TestEqual(TEXT("Original restored (not the first attempt)"), Content, FString(TEXT("original")));
    TestFalse(TEXT("Created file removed"), FPaths::FileExists(FPaths::Combine(Base, TEXT("Source/Test/B.h"))));

    IFileManager::Get().DeleteDirectory(*Base, false, true);
    IFileManager::Get().DeleteDirectory(*Backups, false, true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistPythonPatternsTest, "UEAssist.Python.RiskyPatterns", WorkflowTestFlags)
bool FUEAssistPythonPatternsTest::RunTest(const FString& Parameters)
{
    TestTrue(TEXT("subprocess flagged"), UEAssist::Python::FindRiskyPatterns(TEXT("import subprocess\nsubprocess.run(['x'])")).Num() > 0);
    TestTrue(TEXT("Asset deletion flagged"), UEAssist::Python::FindRiskyPatterns(TEXT("unreal.EditorAssetLibrary.delete_asset('/Game/A')")).Num() > 0);
    TestEqual(TEXT("Plain editor script clean"), UEAssist::Python::FindRiskyPatterns(TEXT("import unreal\nprint(len(unreal.get_editor_subsystem(unreal.EditorActorSubsystem).get_all_level_actors()))")).Num(), 0);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistToolsetSchemaTest, "UEAssist.Toolset.Schema", WorkflowTestFlags)
bool FUEAssistToolsetSchemaTest::RunTest(const FString& Parameters)
{
    const FUEAssistToolRegistry Registry;
    const TSharedPtr<FJsonObject> Schema = UEAssist::Json::Parse(UEAssist::ToolsetBridge::BuildSchemaJson(Registry));
    TestTrue(TEXT("Schema parsed"), Schema.IsValid());
    if (!Schema.IsValid())
    {
        return false;
    }
    TestEqual(TEXT("Toolset name"), Schema->GetStringField(TEXT("name")), FString(TEXT("UEAssist")));
    const TArray<TSharedPtr<FJsonValue>>& ToolsJson = Schema->GetArrayField(TEXT("tools"));
    TestEqual(TEXT("Every tool exposed"), ToolsJson.Num(), Registry.GetTools().Num());
    bool bNamesQualified = true;
    bool bHasRanges = false;
    for (const TSharedPtr<FJsonValue>& Tool : ToolsJson)
    {
        const TSharedPtr<FJsonObject> Object = Tool->AsObject();
        bNamesQualified &= Object->GetStringField(TEXT("name")).StartsWith(TEXT("UEAssist."));
        bNamesQualified &= Object->HasTypedField<EJson::Object>(TEXT("inputSchema"));
        if (Object->GetStringField(TEXT("name")) == TEXT("UEAssist.place_grid"))
        {
            bHasRanges = UEAssist::Json::GetPath(Object, TEXT("inputSchema.properties.rows.maximum")).IsValid();
        }
    }
    TestTrue(TEXT("Names are Toolset.Tool with an input schema"), bNamesQualified);
    TestTrue(TEXT("External schema keeps numeric ranges"), bHasRanges);
    AddInfo(UEAssist::ToolsetBridge::IsSupported()
        ? (UEAssist::ToolsetBridge::IsRegistered() ? TEXT("Toolset Registry présent : toolset UEAssist enregistré.") : TEXT("Toolset Registry présent, toolset non enregistré (sous-système indisponible dans ce contexte)."))
        : TEXT("Toolset Registry absent de ce moteur."));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistMeshyTemplateTest, "UEAssist.Media.Meshy3D", WorkflowTestFlags)
bool FUEAssistMeshyTemplateTest::RunTest(const FString& Parameters)
{
    const TSharedRef<FOnlineMediaJobProvider> Provider = MakeShared<FOnlineMediaJobProvider>();
    Provider->ReloadDefinitions();
    const FUEAssistMediaProviderDef* Meshy = Provider->Find(TEXT("meshy-3d"));
    if (!TestNotNull(TEXT("Meshy template bundled"), Meshy))
    {
        return false;
    }
    TestEqual(TEXT("3D kind"), Meshy->Kind, FString(TEXT("3d")));
    TestEqual(TEXT("GLB result"), Meshy->Format, FString(TEXT("glb")));
    TestEqual(TEXT("Imported as static mesh"), Meshy->ImportAs, FString(TEXT("static_mesh")));
    TestTrue(TEXT("Refine stage after the preview"), Meshy->Followup.IsValid());
    TestTrue(TEXT("Refine uses the preview id"), UEAssist::Json::ContainsPlaceholder(MakeShared<FJsonValueObject>(Meshy->Followup), TEXT("task_id")));

    FUEAssistMediaProviderDef Broken;
    FString Error;
    TestFalse(TEXT("Followup without body rejected"), FOnlineMediaJobProvider::ParseDefinition(
        TEXT("{\"id\":\"x\",\"kind\":\"3d\",\"base_url\":\"http://127.0.0.1:1\",\"submit\":{\"path\":\"/a\",\"body\":{}},\"poll\":{\"path\":\"/a\",\"status_field\":\"s\"},\"result\":{\"url_field\":\"u\"},\"followup\":{\"path\":\"/b\"}}"),
        Broken, Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistRouterWorkTypesTest, "UEAssist.Router.WorkTypes", WorkflowTestFlags)
bool FUEAssistRouterWorkTypesTest::RunTest(const FString& Parameters)
{
    FSettingsGuard Guard;
    const FProviderRegistry EmptyProviders;
    const FCapabilityRouter Router;
    FUEAssistTaskSpec Spec;
    Spec.Prompt = TEXT("test");

    Guard.Rules->bAllowCodeChanges = false;
    Spec.WorkType = EUEAssistWorkType::CppCode;
    FUEAssistRouteDecision Decision = Router.Resolve(Spec, EmptyProviders, nullptr);
    TestTrue(TEXT("C++ blocked by the rules"), Decision.Kind == EUEAssistRouteKind::None && Decision.Reason.Contains(TEXT("désactivées")));

    Guard.Rules->bAllowPythonScripts = false;
    Spec.WorkType = EUEAssistWorkType::PythonScript;
    Decision = Router.Resolve(Spec, EmptyProviders, nullptr);
    TestTrue(TEXT("Python blocked by the rules"), Decision.Kind == EUEAssistRouteKind::None && Decision.Reason.Contains(TEXT("Python")));

    Spec.WorkType = EUEAssistWorkType::Model3D;
    Decision = Router.Resolve(Spec, EmptyProviders, nullptr);
    TestEqual(TEXT("3D media kind"), Decision.MediaKind, FString(TEXT("3d")));
    TestTrue(TEXT("3D is generated online only"), Decision.Kind == EUEAssistRouteKind::None && Decision.Reason.Contains(TEXT("En ligne")));

    Guard.Rules->bAllowOnlineProviders = false;
    Spec.Engine = EUEAssistEngine::Auto;
    Spec.WorkType = EUEAssistWorkType::UnrealActions;
    Decision = Router.Resolve(Spec, EmptyProviders, nullptr);
    TestEqual(TEXT("Auto stays local while online is not allowed"), Decision.Engine, EUEAssistEngine::Local);
    Guard.Restore();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistWizardTest, "UEAssist.Wizard.Recommendation", WorkflowTestFlags)
bool FUEAssistWizardTest::RunTest(const FString& Parameters)
{
    auto Row = [](double SizeGB, int32 Gpu, int32 Total)
    {
        SUEAssistWizard::FModelRowPtr Result = MakeShared<SUEAssistWizard::FModelRow>();
        Result->SizeGB = SizeGB;
        Result->GpuLayers = Gpu;
        Result->TotalLayers = Total;
        Result->bFullyOnGpu = Gpu >= Total;
        return Result;
    };
    TArray<SUEAssistWizard::FModelRowPtr> Rows = { Row(6.1, 20, 32), Row(2.4, 36, 36), Row(3.9, 28, 28) };
    TestEqual(TEXT("Largest model that fits in VRAM"), SUEAssistWizard::PickRecommended(Rows), 2);
    Rows = { Row(6.1, 20, 32), Row(9.0, 10, 48) };
    TestEqual(TEXT("Otherwise the best GPU share"), SUEAssistWizard::PickRecommended(Rows), 0);
    TestEqual(TEXT("6 GB GPU: fast profile"), SUEAssistWizard::RecommendProfile(6144), EUEAssistPerformanceProfile::Fast);
    TestEqual(TEXT("12 GB GPU: balanced"), SUEAssistWizard::RecommendProfile(12288), EUEAssistPerformanceProfile::Balanced);
    TestEqual(TEXT("24 GB GPU: quality"), SUEAssistWizard::RecommendProfile(24576), EUEAssistPerformanceProfile::Quality);
    return true;
}

// The panel and the assistant build and refresh with the module's real services (no rendering needed).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistWidgetsTest, "UEAssist.UI.Construct", WorkflowTestFlags)
bool FUEAssistWidgetsTest::RunTest(const FString& Parameters)
{
    if (!FSlateApplication::IsInitialized())
    {
        AddInfo(TEXT("Slate non initialisé : test ignoré."));
        return true;
    }
    const FUEAssistEditorModule& Module = FModuleManager::GetModuleChecked<FUEAssistEditorModule>(TEXT("UEAssistEditor"));
    const FUEAssistServices& Services = Module.GetServices();
    const TSharedRef<SUEAssistPanel> Panel = SNew(SUEAssistPanel)
        .Orchestrator(Services.Orchestrator)
        .ToolRegistry(Services.Tools)
        .LocalServer(Services.LocalServer)
        .OnlineMedia(Services.OnlineMedia);
    Panel->SlatePrepass(1.0f);
    TestTrue(TEXT("Panel has content"), Panel->GetDesiredSize().X > 0.0f);

    const double Start = FPlatformTime::Seconds();
    const TSharedRef<SUEAssistWizard> Wizard = SNew(SUEAssistWizard).Orchestrator(Services.Orchestrator);
    Wizard->SlatePrepass(1.0f);
    AddInfo(FString::Printf(TEXT("Assistant construit en %.2f s (détection GPU, llama-server, GGUF)."), FPlatformTime::Seconds() - Start));
    TestTrue(TEXT("Wizard has content"), Wizard->GetDesiredSize().Y > 0.0f);
    AddInfo(TEXT("Emplacements llama-server trouvés : ") + FString::Join(SUEAssistWizard::FindLlamaServerCandidates(), TEXT(", ")));
    AddInfo(TEXT("Dossiers de modèles trouvés : ") + FString::Join(SUEAssistWizard::FindModelFolderCandidates(), TEXT(", ")));
    return true;
}

// Proposal execution without any model: success, bounded failure, rejection.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistProposalFlowTest, "UEAssist.Orchestrator.ProposalFlow", WorkflowTestFlags)
bool FUEAssistProposalFlowTest::RunTest(const FString& Parameters)
{
    if (!UEAssist::Python::IsAvailable())
    {
        AddInfo(TEXT("Python Editor Script Plugin inactif : test ignoré."));
        return true;
    }
    FSettingsGuard Guard;
    Guard.Rules->bAllowPythonScripts = true;
    Guard.Rules->MaxCorrectionAttempts = 1;
    UEAssist::SetConfirmOverrideForTests(true);

    const FString StorePath = TestDir(TEXT("task_state_flow.json"));
    IFileManager::Get().Delete(*StorePath, false, true, true);
    TSharedRef<FProviderRegistry> Providers = MakeShared<FProviderRegistry>();
    TSharedRef<FAgentOrchestrator> Orchestrator = MakeShared<FAgentOrchestrator>();
    Orchestrator->Initialize(Providers, MakeShared<FUEAssistToolRegistry>(), nullptr, StorePath);

    FUEAssistTaskSpec Spec;
    Spec.Prompt = TEXT("Test");
    Spec.WorkType = EUEAssistWorkType::PythonScript;

    const FString Good = Orchestrator->SubmitProposalForTests(Spec, PythonProposal(TEXT("print('UE_ASSIST_OK')")));
    TestTrue(TEXT("Queue paused while a script waits"), Orchestrator->IsQueuePaused());
    const FUEAssistToolResult GoodResult = Orchestrator->ApplyProposal(Good);
    TestTrue(FString::Printf(TEXT("Script ran (%s)"), *GoodResult.Message), GoodResult.bSuccess && GoodResult.Message.Contains(TEXT("UE_ASSIST_OK")));
    TestEqual(TEXT("Done"), Orchestrator->GetStore().Find(Good)->Status, EUEAssistTaskStatus::Done);

    // The failing script logs its traceback as errors: expected here.
    AddExpectedError(TEXT("Traceback|boom|in <module>"), EAutomationExpectedErrorFlags::Contains, 0);
    const FString Bad = Orchestrator->SubmitProposalForTests(Spec, PythonProposal(TEXT("raise RuntimeError('boom')")));
    const FUEAssistToolResult BadResult = Orchestrator->ApplyProposal(Bad);
    TestFalse(TEXT("Failure reported"), BadResult.bSuccess);
    const FUEAssistTaskRecord* BadRecord = Orchestrator->GetStore().Find(Bad);
    TestEqual(TEXT("Correction limit reached: the user decides"), BadRecord->Status, EUEAssistTaskStatus::NeedsUserDecision);
    TestTrue(TEXT("Exception kept for the user"), BadRecord->LastError.Contains(TEXT("boom")));

    // Every call of the API memo given to the model must run on this engine version.
    const FString Memo = Orchestrator->SubmitProposalForTests(Spec, PythonProposal(TEXT(
        "import unreal\n"
        "actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)\n"
        "mesh = unreal.EditorAssetLibrary.load_asset('/Engine/BasicShapes/Cube.Cube')\n"
        "actor = actors.spawn_actor_from_class(unreal.StaticMeshActor, unreal.Vector(0.0, 0.0, 50.0), unreal.Rotator(0.0, 0.0, 0.0))\n"
        "actor.static_mesh_component.set_static_mesh(mesh)\n"
        "actor.set_actor_label('AI_Memo_Check')\n"
        "actor.set_actor_location(unreal.Vector(200.0, 0.0, 50.0), False, False)\n"
        "actor.set_actor_rotation(unreal.Rotator(0.0, 0.0, 45.0), False)\n"
        "actor.set_actor_scale3d(unreal.Vector(1.0, 1.0, 2.0))\n"
        "found = [a for a in actors.get_all_level_actors() if a.get_actor_label() == 'AI_Memo_Check']\n"
        "print('MEMO_OK', len(found), actor.get_actor_location().x, len(actors.get_selected_level_actors()) >= 0)\n"
        "actors.destroy_actor(actor)\n")));
    const FUEAssistToolResult MemoResult = Orchestrator->ApplyProposal(Memo);
    TestTrue(FString::Printf(TEXT("API memo valid on this engine (%s)"), *MemoResult.Message), MemoResult.bSuccess && MemoResult.Message.Contains(TEXT("MEMO_OK 1 200")));

    const FString Rejected = Orchestrator->SubmitProposalForTests(Spec, PythonProposal(TEXT("print(1)")));
    TestTrue(TEXT("Rejected"), Orchestrator->RejectProposal(Rejected));
    TestEqual(TEXT("Cancelled"), Orchestrator->GetStore().Find(Rejected)->Status, EUEAssistTaskStatus::Cancelled);
    TestFalse(TEXT("Queue free again"), Orchestrator->IsQueuePaused());

    Orchestrator->Shutdown();
    Guard.Restore();
    IFileManager::Get().Delete(*StorePath, false, true, true);
    return true;
}

namespace
{
    // Shared state of the model-backed loop tests.
    struct FLoopState
    {
        FSettingsGuard Guard;
        TSharedPtr<FUEAssistResourceGovernor> Governor;
        TSharedPtr<FLocalLlamaServer> Server;
        TSharedPtr<FProviderRegistry> Providers;
        TSharedPtr<FAgentOrchestrator> Orchestrator;
        FString StorePath;
        FString BrokenTask;
        FString GeneratedTask;
        double Start = 0.0;
        int32 Step = 0;

        bool Setup(const FString& Exe, const FString& Model, const TCHAR* StoreName, bool bDeleteStore)
        {
            Guard.Settings->LlamaServerPath.FilePath = Exe;
            Guard.Settings->MainModelPath.FilePath = Model;
            Guard.Settings->CoderModelPath.FilePath.Reset();
            Guard.Settings->ServerPort = 8096;
            Guard.Settings->ReviewMode = EUEAssistReviewMode::None;
            Guard.Settings->bUseLiveCoding = false;
            Guard.Rules->ApplyPreset(EUEAssistRulePreset::Libre);
            Guard.Rules->MaxCorrectionAttempts = 3;
            Guard.Rules->AllowedSourceDirs = { TEXT("Source") };
            UEAssist::SetConfirmOverrideForTests(true);

            StorePath = TestDir(StoreName);
            if (bDeleteStore)
            {
                IFileManager::Get().Delete(*StorePath, false, true, true);
            }
            Governor = MakeShared<FUEAssistResourceGovernor>();
            Server = MakeShared<FLocalLlamaServer>();
            Providers = MakeShared<FProviderRegistry>();
            Providers->Initialize(Server.ToSharedRef(), Governor.ToSharedRef());
            Orchestrator = MakeShared<FAgentOrchestrator>();
            Orchestrator->Initialize(Providers.ToSharedRef(), MakeShared<FUEAssistToolRegistry>(), nullptr, StorePath);
            Start = FPlatformTime::Seconds();
            return true;
        }

        void Cleanup()
        {
            if (Orchestrator.IsValid())
            {
                Orchestrator->Shutdown();
            }
            if (Server.IsValid())
            {
                Server->Stop(TEXT("Fin du test."));
            }
            Guard.Restore();
        }

        EUEAssistTaskStatus StatusOf(const FString& TaskId) const
        {
            const FUEAssistTaskRecord* Record = Orchestrator->GetStore().Find(TaskId);
            return Record ? Record->Status : EUEAssistTaskStatus::Failed;
        }
    };

    bool IsSettled(EUEAssistTaskStatus Status)
    {
        return Status == EUEAssistTaskStatus::Done || Status == EUEAssistTaskStatus::Failed || Status == EUEAssistTaskStatus::Cancelled
            || Status == EUEAssistTaskStatus::NeedsUserDecision || Status == EUEAssistTaskStatus::Interrupted;
    }
}

// Python correction loop with the real local model: a broken script is fixed by the model and runs; then a script is
// written from a request. Needs UE_ASSIST_TEST_GGUF (UE_ASSIST_TEST_LLAMA_SERVER optional: empty = shipped llama.cpp).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistPythonLoopTest, "UEAssist.Integration.PythonLoop", WorkflowTestFlags)
bool FUEAssistPythonLoopTest::RunTest(const FString& Parameters)
{
    const FString Exe = FPlatformMisc::GetEnvironmentVariable(TEXT("UE_ASSIST_TEST_LLAMA_SERVER"));
    const FString Model = FPlatformMisc::GetEnvironmentVariable(TEXT("UE_ASSIST_TEST_GGUF"));
    if (Model.IsEmpty() || !FPaths::FileExists(Model) || (!Exe.IsEmpty() && !FPaths::FileExists(Exe)) || !UEAssist::Python::IsAvailable())
    {
        AddInfo(TEXT("UE_ASSIST_TEST_GGUF non défini (ou UE_ASSIST_TEST_LLAMA_SERVER introuvable) ou Python inactif : test ignoré."));
        return true;
    }
    const TSharedRef<FLoopState> State = MakeShared<FLoopState>();
    State->Setup(Exe, Model, TEXT("task_state_python.json"), true);

    FUEAssistTaskSpec Spec;
    Spec.Prompt = TEXT("Affiche dans le journal le nombre d'acteurs du niveau courant.");
    Spec.WorkType = EUEAssistWorkType::PythonScript;
    // str + int: a TypeError the model has to fix from the exception message.
    State->BrokenTask = State->Orchestrator->SubmitProposalForTests(Spec, PythonProposal(TEXT(
        "import unreal\n"
        "actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem).get_all_level_actors()\n"
        "print('Nombre d acteurs : ' + len(actors))\n")));
    // Python tracebacks of the failing attempts are logged as errors: they are part of the scenario.
    AddExpectedError(TEXT("Traceback|\\w+Error|in <module>|File \"<string>\""), EAutomationExpectedErrorFlags::Contains, 0);
    const FUEAssistToolResult First = State->Orchestrator->ApplyProposal(State->BrokenTask);
    TestFalse(TEXT("The injected script fails"), First.bSuccess);
    TestEqual(TEXT("Correction queued"), State->StatusOf(State->BrokenTask), EUEAssistTaskStatus::Queued);

    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]() -> bool
    {
        if (FPlatformTime::Seconds() - State->Start > 1500.0)
        {
            AddError(TEXT("Boucle Python : délai de 1500 s dépassé."));
            State->Cleanup();
            return true;
        }
        if (State->Step == 0)
        {
            const EUEAssistTaskStatus Status = State->StatusOf(State->BrokenTask);
            if (!IsSettled(Status))
            {
                return false;
            }
            const FUEAssistTaskRecord* Record = State->Orchestrator->GetStore().Find(State->BrokenTask);
            AddInfo(FString::Printf(TEXT("Correction : %s après %d tentative(s). %s %s"), FUEAssistTaskStore::StatusLabel(Status), Record->Attempts, *Record->ResultSummary, *Record->LastError));
            TestEqual(TEXT("Broken script fixed by the model"), Status, EUEAssistTaskStatus::Done);
            TestTrue(TEXT("Fixed in a bounded number of attempts"), Record->Attempts >= 2 && Record->Attempts <= 3);

            FUEAssistTaskSpec NextSpec;
            NextSpec.Prompt = TEXT("Crée 3 cubes alignés sur l'axe X, espacés de 2 m, posés au-dessus du sol, nommés AI_Cube_1 à AI_Cube_3 (StaticMeshActor avec /Engine/BasicShapes/Cube).");
            NextSpec.WorkType = EUEAssistWorkType::PythonScript;
            State->GeneratedTask = State->Orchestrator->Submit(NextSpec);
            State->Step = 1;
            return false;
        }
        const EUEAssistTaskStatus Status = State->StatusOf(State->GeneratedTask);
        if (Status == EUEAssistTaskStatus::AwaitingApproval)
        {
            if (const TSharedPtr<FUEAssistProposal> Proposal = State->Orchestrator->GetProposal(State->GeneratedTask))
            {
                AddInfo(TEXT("Script proposé :\n") + Proposal->Script);
            }
            const FUEAssistToolResult Applied = State->Orchestrator->ApplyProposal(State->GeneratedTask);
            AddInfo(TEXT("Exécution : ") + Applied.Message);
            return false;
        }
        if (!IsSettled(Status))
        {
            return false;
        }
        const FUEAssistTaskRecord* Record = State->Orchestrator->GetStore().Find(State->GeneratedTask);
        AddInfo(FString::Printf(TEXT("Script généré : %s après %d tentative(s). %s %s"), FUEAssistTaskStore::StatusLabel(Status), Record->Attempts, *Record->ResultSummary, *Record->LastError));
        TestEqual(TEXT("Generated script ran"), Status, EUEAssistTaskStatus::Done);
        State->Cleanup();
        return true;
    }));
    return true;
}

namespace
{
    // Probe file of the C++ loop tests, in the host project's primary module (Source/<Project>/, as in a new C++ project).
    FString CppProbePath()
    {
        return FString::Printf(TEXT("Source/%s/UEAssistProbe.cpp"), FApp::GetProjectName());
    }
}

// C++ correction loop through the external build, across editor restarts (as for a user):
//   stage 1 writes a probe file with a compile error and starts the helper; the editor exits and the helper builds;
//   stage 2 (next run) reads the failed build, the model fixes the file, the helper builds again;
//   stage 3 reads the successful build. Needs UE_ASSIST_TEST_CPP_LOOP=1 plus the model variables.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistCppLoopTest, "UEAssist.Integration.CppLoop", WorkflowTestFlags)
bool FUEAssistCppLoopTest::RunTest(const FString& Parameters)
{
    const FString Exe = FPlatformMisc::GetEnvironmentVariable(TEXT("UE_ASSIST_TEST_LLAMA_SERVER"));
    const FString Model = FPlatformMisc::GetEnvironmentVariable(TEXT("UE_ASSIST_TEST_GGUF"));
    if (FPlatformMisc::GetEnvironmentVariable(TEXT("UE_ASSIST_TEST_CPP_LOOP")) != TEXT("1") || Model.IsEmpty() || !UEAssist::Build::IsCodeProject())
    {
        AddInfo(TEXT("UE_ASSIST_TEST_CPP_LOOP=1 et UE_ASSIST_TEST_GGUF sont nécessaires : test ignoré."));
        return true;
    }
    const TSharedRef<FLoopState> State = MakeShared<FLoopState>();
    const TCHAR* StoreName = TEXT("task_state_cpp.json");
    const bool bFirstStage = !FPaths::FileExists(TestDir(StoreName));
    State->Setup(Exe, Model, StoreName, false);
    State->Orchestrator->SetExternalBuildOptionsForTests(false, false);

    if (bFirstStage)
    {
        FUEAssistProposal Proposal;
        Proposal.Kind = EUEAssistProposalKind::CodeChange;
        Proposal.Summary = TEXT("Fonction de test (avec une erreur volontaire).");
        FUEAssistFileChange File;
        File.Path = CppProbePath();
        File.NewContent = TEXT(
            "#include \"CoreMinimal.h\"\n\n"
            "// Written by the UE Assist C++ loop test.\n"
            "int32 UEAssistProbeSum(int32 A, int32 B)\n"
            "{\n"
            "    return A + B + MissingOffset;\n"
            "}\n");
        Proposal.Files.Add(File);
        FUEAssistTaskSpec Spec;
        Spec.Prompt = FString::Printf(TEXT("Ajoute dans %s une fonction libre int32 UEAssistProbeSum(int32 A, int32 B) qui renvoie A + B."), *CppProbePath());
        Spec.WorkType = EUEAssistWorkType::CppCode;
        const FString TaskId = State->Orchestrator->SubmitProposalForTests(Spec, Proposal);
        const FUEAssistToolResult Result = State->Orchestrator->ApplyProposal(TaskId);
        AddInfo(TEXT("Étape 1 : ") + Result.Message);
        TestEqual(TEXT("External build started"), State->StatusOf(TaskId), EUEAssistTaskStatus::AwaitingBuild);
        State->Cleanup();
        return true;
    }

    const TArray<FUEAssistTaskRecord>& Tasks = State->Orchestrator->GetStore().GetAll();
    State->BrokenTask = Tasks.Num() > 0 ? Tasks[0].Id : FString();
    State->Orchestrator->ResumeAfterRestart();

    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]() -> bool
    {
        const EUEAssistTaskStatus Status = State->StatusOf(State->BrokenTask);
        if (FPlatformTime::Seconds() - State->Start > 1500.0)
        {
            AddError(TEXT("Boucle C++ : délai de 1500 s dépassé."));
            State->Cleanup();
            return true;
        }
        if (Status == EUEAssistTaskStatus::Queued || Status == EUEAssistTaskStatus::Running || Status == EUEAssistTaskStatus::AwaitingApproval)
        {
            return false;
        }
        const FUEAssistTaskRecord* Record = State->Orchestrator->GetStore().Find(State->BrokenTask);
        AddInfo(FString::Printf(TEXT("Étape suivante : %s, tentatives %d. %s %s"), FUEAssistTaskStore::StatusLabel(Status), Record ? Record->Attempts : 0,
            Record ? *Record->ResultSummary : TEXT(""), Record ? *Record->LastError : TEXT("")));
        TestTrue(TEXT("Build relaunched after the fix, or finished"), Status == EUEAssistTaskStatus::AwaitingBuild || Status == EUEAssistTaskStatus::Done);
        const bool bDone = Status == EUEAssistTaskStatus::Done;
        if (bDone)
        {
            TestTrue(TEXT("Fixed after at least one correction"), Record && Record->Attempts >= 2);
        }
        // Cleanup saves the store: delete it afterwards so the driver sees the loop is over.
        State->Cleanup();
        if (bDone)
        {
            IFileManager::Get().Delete(*State->StorePath, false, true, true);
        }
        return true;
    }));
    return true;
}

// C++ correction loop through Live Coding, without closing the editor. Tools/run_live_coding_test.ps1 compiles
// Source/<Project>/UEAssistProbe.cpp into the project first, then runs this test: the proposal adds a function with a
// compile error to that existing .cpp, Live Coding reports the error, the local model fixes it, Live Coding patches.
// Needs UE_ASSIST_TEST_LIVE_CODING=1 plus the model variables.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistLiveCodingTest, "UEAssist.Integration.LiveCoding", WorkflowTestFlags)
bool FUEAssistLiveCodingTest::RunTest(const FString& Parameters)
{
    const FString Exe = FPlatformMisc::GetEnvironmentVariable(TEXT("UE_ASSIST_TEST_LLAMA_SERVER"));
    const FString Model = FPlatformMisc::GetEnvironmentVariable(TEXT("UE_ASSIST_TEST_GGUF"));
    const FString ProbePath = CppProbePath();
    if (FPlatformMisc::GetEnvironmentVariable(TEXT("UE_ASSIST_TEST_LIVE_CODING")) != TEXT("1") || Model.IsEmpty())
    {
        AddInfo(TEXT("UE_ASSIST_TEST_LIVE_CODING=1 et UE_ASSIST_TEST_GGUF sont nécessaires : test ignoré."));
        return true;
    }
    if (!FPaths::FileExists(FPaths::Combine(FPaths::ProjectDir(), ProbePath)))
    {
        AddError(ProbePath + TEXT(" absent : lancer ce test avec Tools/run_live_coding_test.ps1 (il compile le fichier d'abord)."));
        return true;
    }
    if (!UEAssist::Build::IsLiveCodingReady())
    {
        AddError(TEXT("Live Coding indisponible dans cette session (désactivé dans les préférences ou modules rechargés)."));
        return true;
    }

    const TSharedRef<FLoopState> State = MakeShared<FLoopState>();
    State->Setup(Exe, Model, TEXT("task_state_live_coding.json"), true);
    State->Guard.Settings->bUseLiveCoding = true;
    State->Orchestrator->SetExternalBuildOptionsForTests(false, false);

    FUEAssistProposal Proposal;
    Proposal.Kind = EUEAssistProposalKind::CodeChange;
    Proposal.Summary = TEXT("Nouvelle fonction (avec une erreur volontaire).");
    FUEAssistFileChange File;
    File.Path = ProbePath;
    File.NewContent = TEXT(
        "#include \"CoreMinimal.h\"\n\n"
        "// Written by the UE Assist Live Coding test.\n"
        "int32 UEAssistProbeSum(int32 A, int32 B)\n"
        "{\n"
        "    return A + B;\n"
        "}\n\n"
        "int32 UEAssistProbeTriple(int32 A)\n"
        "{\n"
        "    return A * TripleFactor;\n"
        "}\n");
    Proposal.Files.Add(File);
    FUEAssistTaskSpec Spec;
    Spec.Prompt = FString::Printf(TEXT("Ajoute dans %s une fonction libre int32 UEAssistProbeTriple(int32 A) qui renvoie A * 3, sans modifier UEAssistProbeSum."), *ProbePath);
    Spec.WorkType = EUEAssistWorkType::CppCode;
    State->BrokenTask = State->Orchestrator->SubmitProposalForTests(Spec, Proposal);

    // Live Coding compiles synchronously: the failure and its diagnostics are known when ApplyProposal returns.
    // The deliberate compile error is logged as an error by Live Coding: part of the scenario.
    AddExpectedError(TEXT("Live coding failed"), EAutomationExpectedErrorFlags::Contains, 0);
    const double CompileStart = FPlatformTime::Seconds();
    const FUEAssistToolResult First = State->Orchestrator->ApplyProposal(State->BrokenTask);
    const FUEAssistTaskRecord* FirstRecord = State->Orchestrator->GetStore().Find(State->BrokenTask);
    AddInfo(FString::Printf(TEXT("Première compilation Live Coding (%.1f s) : %s"), FPlatformTime::Seconds() - CompileStart, *First.Message.Left(1200)));
    AddInfo(FString::Printf(TEXT("Réglages après Live Coding : même objet=%s, llama-server=« %s », modèle=« %s »"),
        GetMutableDefault<UUEAssistSettings>() == State->Guard.Settings ? TEXT("oui") : TEXT("non"),
        *GetDefault<UUEAssistSettings>()->LlamaServerPath.FilePath, *GetDefault<UUEAssistSettings>()->MainModelPath.FilePath));
    TestFalse(TEXT("The error is reported by Live Coding"), First.bSuccess);
    TestEqual(TEXT("Correction queued without closing the editor"), State->StatusOf(State->BrokenTask), EUEAssistTaskStatus::Queued);
    TestTrue(TEXT("Compiler diagnostics captured from Live Coding"), FirstRecord && (FirstRecord->LastError.Contains(TEXT("TripleFactor")) || FirstRecord->LastError.Contains(TEXT("C2065"))));

    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]() -> bool
    {
        const EUEAssistTaskStatus Status = State->StatusOf(State->BrokenTask);
        if (FPlatformTime::Seconds() - State->Start > 1200.0)
        {
            AddError(TEXT("Live Coding : délai de 1200 s dépassé."));
            State->Cleanup();
            return true;
        }
        // AwaitingBuild means the plugin fell back to the external build: a failure for this test, no need to wait.
        if (!IsSettled(Status) && Status != EUEAssistTaskStatus::AwaitingBuild)
        {
            return false;
        }
        const FUEAssistTaskRecord* Record = State->Orchestrator->GetStore().Find(State->BrokenTask);
        AddInfo(FString::Printf(TEXT("Résultat : %s, tentatives %d. %s %s"), FUEAssistTaskStore::StatusLabel(Status), Record ? Record->Attempts : 0,
            Record ? *Record->ResultSummary : TEXT(""), Record ? *Record->LastError : TEXT("")));
        TestEqual(TEXT("Fixed and patched by Live Coding"), Status, EUEAssistTaskStatus::Done);
        TestTrue(TEXT("Compiled with Live Coding"), Record && Record->ResultSummary.Contains(TEXT("Live Coding")));
        TestTrue(TEXT("At least one correction"), Record && Record->Attempts >= 2);
        State->Cleanup();
        IFileManager::Get().Delete(*State->StorePath, false, true, true);
        return true;
    }));
    return true;
}

namespace
{
    // Write tool of the panel-confirmation steps: changes a private object inside the tool's undo transaction.
    class FMockWriteProbe final : public IUEAssistExtension
    {
    public:
        FMockWriteProbe()
        {
            Target = NewObject<UUEAssistSettings>(CreatePackage(TEXT("/Temp/UEAssistMockProbe")), NAME_None, RF_Transactional);
            Target->AddToRoot();
            Target->AgentMaxSteps = 1;
        }
        virtual ~FMockWriteProbe() override
        {
            Target->RemoveFromRoot();
        }
        virtual FString GetExtensionName() const override { return TEXT("mock-probe"); }
        virtual TArray<FUEAssistExtensionTool> GetAgentTools() const override
        {
            FUEAssistExtensionTool Write;
            Write.Spec.Name = TEXT("confirm_probe_write");
            Write.Spec.Description = TEXT("Writes the test value.");
            Write.Spec.bWrites = true;
            UUEAssistSettings* Object = Target;
            Write.Execute = [Object](const TSharedPtr<FJsonObject>&, bool& bOutError)
            {
                Object->Modify();
                Object->AgentMaxSteps = 42;
                bOutError = false;
                return FString(TEXT("written"));
            };
            return { Write };
        }
        UUEAssistSettings* Target = nullptr;
    };

    struct FMockState
    {
        FSettingsGuard Guard;
        // Panel-confirmation steps: the registered write tool and whether the agent asked.
        TSharedPtr<FMockWriteProbe> Probe;
        bool bAsked = false;
        TSharedPtr<FUEAssistResourceGovernor> Governor;
        TSharedPtr<FLocalLlamaServer> Server;
        TSharedPtr<FOnlineMediaJobProvider> OnlineMedia;
        TSharedPtr<FProviderRegistry> Providers;
        TSharedPtr<FAgentOrchestrator> Orchestrator;
        FString StorePath;
        FString CurrentTask;
        int32 Step = 0;
        double StepStart = 0.0;
        TArray<FString> Report;
    };
}

// Online and media paths end to end against Tools/mock_providers.py (loopback, fake key): Anthropic and OpenAI-compatible
// streaming, structured plans, a two-stage 3D job imported as a static mesh, an online image job imported as a texture.
// Needs UE_ASSIST_TEST_MOCK_URL (e.g. http://127.0.0.1:8765).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistMockProvidersTest, "UEAssist.Integration.MockProviders", WorkflowTestFlags)
bool FUEAssistMockProvidersTest::RunTest(const FString& Parameters)
{
    const FString Url = FPlatformMisc::GetEnvironmentVariable(TEXT("UE_ASSIST_TEST_MOCK_URL"));
    if (Url.IsEmpty())
    {
        AddInfo(TEXT("UE_ASSIST_TEST_MOCK_URL non défini : test ignoré."));
        return true;
    }
    const TSharedRef<FMockState> State = MakeShared<FMockState>();
    UUEAssistSettings* Settings = State->Guard.Settings;
    UUEAssistProjectSettings* Rules = State->Guard.Rules;
    FPlatformMisc::SetEnvironmentVar(TEXT("UE_ASSIST_MOCK_KEY"), TEXT("mock-key"));
    Rules->ApplyPreset(EUEAssistRulePreset::Standard);
    Rules->bAllowOnlineProviders = true;
    Rules->AllowedContentRoots = { TEXT("/Game/UEAssist/AI_Sandbox") };
    Settings->ReviewMode = EUEAssistReviewMode::None;
    Settings->OnlineLLM = EUEAssistOnlineLLM::Anthropic;
    Settings->AnthropicBaseUrl = Url;
    Settings->AnthropicModel = TEXT("claude-opus-5-5");
    Settings->AnthropicApiKeyName = TEXT("UE_ASSIST_MOCK_KEY");
    Settings->OpenAIBaseUrl = Url + TEXT("/v1");
    Settings->OpenAIModel = TEXT("mock-gpt");
    Settings->OpenAIApiKeyName = TEXT("UE_ASSIST_MOCK_KEY");
    Settings->Online3DProviderId = TEXT("meshy-mock");
    Settings->OnlineImageProviderId = TEXT("image-mock");
    Settings->Import3DTargetSizeCm = 200.0f;
    Settings->bImport3DCollision = true;

    UEAssist::SetConfirmOverrideForTests(true);
    // Provenance of the test imports goes to a throwaway memory, not to <Project>/UE_ASSIST.
    FUEAssistProjectMemory::SetRootForTests(TestDir(TEXT("memory")));

    State->Governor = MakeShared<FUEAssistResourceGovernor>();
    State->Server = MakeShared<FLocalLlamaServer>();

    State->OnlineMedia = MakeShared<FOnlineMediaJobProvider>();
    State->OnlineMedia->ReloadDefinitions();
    if (const FUEAssistMediaProviderDef* Meshy = State->OnlineMedia->Find(TEXT("meshy-3d")))
    {
        FUEAssistMediaProviderDef Mock = *Meshy;
        Mock.Id = TEXT("meshy-mock");
        Mock.BaseUrl = Url + TEXT("/openapi/v2");
        Mock.ApiKeyName = TEXT("UE_ASSIST_MOCK_KEY");
        Mock.Poll = MakeShared<FJsonObject>(*Meshy->Poll);
        Mock.Poll->SetNumberField(TEXT("interval_s"), 1.0);
        State->OnlineMedia->AddDefinition(Mock);
    }
    // An image provider described in JSON, as a user would add one in UE_ASSIST/providers.
    FUEAssistMediaProviderDef Image;
    FString DefinitionError;
    const bool bImageParsed = FOnlineMediaJobProvider::ParseDefinition(FString::Printf(TEXT(
        "{\"id\":\"image-mock\",\"display_name\":\"Images (mock)\",\"kind\":\"image\",\"base_url\":\"%s/v1/images\",\"api_key_env\":\"UE_ASSIST_MOCK_KEY\","
        "\"submit\":{\"path\":\"/jobs\",\"id_field\":\"id\",\"body\":{\"prompt\":\"{{prompt}}\",\"seed\":\"{{seed}}\"}},"
        "\"poll\":{\"path\":\"/jobs/{{task_id}}\",\"status_field\":\"status\",\"done_values\":[\"succeeded\"],\"failed_values\":[\"failed\"],\"interval_s\":1},"
        "\"result\":{\"url_field\":\"output.url\",\"format\":\"png\"}}"), *Url), Image, DefinitionError);
    TestTrue(FString::Printf(TEXT("Image provider definition (%s)"), *DefinitionError), bImageParsed);
    State->OnlineMedia->AddDefinition(Image);
    State->Providers = MakeShared<FProviderRegistry>();
    State->Providers->Initialize(State->Server.ToSharedRef(), State->Governor.ToSharedRef());
    State->Orchestrator = MakeShared<FAgentOrchestrator>();
    State->StorePath = TestDir(TEXT("task_state_mock.json"));
    IFileManager::Get().Delete(*State->StorePath, false, true, true);
    State->Orchestrator->Initialize(State->Providers.ToSharedRef(), MakeShared<FUEAssistToolRegistry>(), State->OnlineMedia, State->StorePath);

    struct FStep
    {
        const TCHAR* Name;
        EUEAssistEngine Engine;
        EUEAssistWorkType WorkType;
        EUEAssistOnlineLLM LLM;
        EUEAssistTaskStatus Expected;
        const TCHAR* ExpectedText;
        // Chat: steps with the same conversation send the earlier exchanges back.
        const TCHAR* Conversation = TEXT("");
        bool bAttachImage = false;
        // Agent write confirmed in the panel by the test: 1 Appliquer, 2 Refuser (0: answers forced as usual).
        int32 PanelAnswer = 0;
    };
    static const FStep Steps[] = {
        { TEXT("Anthropic texte"), EUEAssistEngine::Online, EUEAssistWorkType::TextCode, EUEAssistOnlineLLM::Anthropic, EUEAssistTaskStatus::Done, TEXT("mock Anthropic") },
        { TEXT("Anthropic conversation 1"), EUEAssistEngine::Online, EUEAssistWorkType::TextCode, EUEAssistOnlineLLM::Anthropic, EUEAssistTaskStatus::Done, TEXT("mock Anthropic"), TEXT("chat-mock") },
        { TEXT("Anthropic conversation 2 + image"), EUEAssistEngine::Online, EUEAssistWorkType::TextCode, EUEAssistOnlineLLM::Anthropic, EUEAssistTaskStatus::Done, TEXT("Suite (3 messages) image reçue"), TEXT("chat-mock"), true },
        { TEXT("OpenAI image jointe"), EUEAssistEngine::Online, EUEAssistWorkType::TextCode, EUEAssistOnlineLLM::OpenAICompatible, EUEAssistTaskStatus::Done, TEXT("mock OpenAI. image reçue"), TEXT(""), true },
        { TEXT("Anthropic agent (outil puis réponse)"), EUEAssistEngine::Online, EUEAssistWorkType::Agent, EUEAssistOnlineLLM::Anthropic, EUEAssistTaskStatus::Done, TEXT("agent mock") },
        { TEXT("OpenAI agent (outil puis réponse)"), EUEAssistEngine::Online, EUEAssistWorkType::Agent, EUEAssistOnlineLLM::OpenAICompatible, EUEAssistTaskStatus::Done, TEXT("agent mock") },
        { TEXT("Agent, écriture acceptée dans le panneau [write-probe]"), EUEAssistEngine::Online, EUEAssistWorkType::Agent, EUEAssistOnlineLLM::Anthropic, EUEAssistTaskStatus::Done, TEXT("agent mock"), TEXT(""), false, 1 },
        { TEXT("Agent, écriture refusée dans le panneau [write-probe]"), EUEAssistEngine::Online, EUEAssistWorkType::Agent, EUEAssistOnlineLLM::Anthropic, EUEAssistTaskStatus::Done, TEXT("agent mock"), TEXT(""), false, 2 },
        { TEXT("Anthropic plan structuré"), EUEAssistEngine::Online, EUEAssistWorkType::UnrealActions, EUEAssistOnlineLLM::Anthropic, EUEAssistTaskStatus::AwaitingApproval, TEXT("create_floor") },
        { TEXT("OpenAI texte"), EUEAssistEngine::Online, EUEAssistWorkType::TextCode, EUEAssistOnlineLLM::OpenAICompatible, EUEAssistTaskStatus::Done, TEXT("mock OpenAI") },
        { TEXT("OpenAI plan structuré"), EUEAssistEngine::Online, EUEAssistWorkType::UnrealActions, EUEAssistOnlineLLM::OpenAICompatible, EUEAssistTaskStatus::AwaitingApproval, TEXT("setup_lighting") },
        { TEXT("3D en ligne (ébauche + finition)"), EUEAssistEngine::Online, EUEAssistWorkType::Model3D, EUEAssistOnlineLLM::Anthropic, EUEAssistTaskStatus::Done, TEXT("maillage statique") },
        { TEXT("Image en ligne"), EUEAssistEngine::Online, EUEAssistWorkType::Image, EUEAssistOnlineLLM::Anthropic, EUEAssistTaskStatus::Done, TEXT("T_AI_") },
    };

    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]() -> bool
    {
        auto Finish = [this, State]()
        {
            for (const FString& Line : State->Report)
            {
                AddInfo(Line);
            }
            if (State->Probe.IsValid())
            {
                IModularFeatures::Get().UnregisterModularFeature(IUEAssistExtension::GetModularFeatureName(), State->Probe.Get());
                State->Probe.Reset();
            }
            State->Orchestrator->Shutdown();
            State->Guard.Restore();
            FUEAssistProjectMemory::SetRootForTests(FString());
            IFileManager::Get().DeleteDirectory(*TestDir(TEXT("memory")), false, true);
            // Only the mock provider's own downloads: Saved/UE_ASSIST/media also holds the user's real results.
            for (const TCHAR* MockProvider : { TEXT("meshy-mock"), TEXT("image-mock") })
            {
                IFileManager::Get().DeleteDirectory(*FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("UE_ASSIST"), TEXT("media"), MockProvider), false, true);
            }
            IFileManager::Get().Delete(*State->StorePath, false, true, true);
            return true;
        };

        if (State->Step >= UE_ARRAY_COUNT(Steps))
        {
            return Finish();
        }
        const FStep& Step = Steps[State->Step];
        if (State->CurrentTask.IsEmpty())
        {
            State->Guard.Settings->OnlineLLM = Step.LLM;
            FUEAssistTaskSpec Spec;
            Spec.Prompt = FString::Printf(TEXT("Test mock : %s"), Step.Name);
            Spec.Engine = Step.Engine;
            Spec.WorkType = Step.WorkType;
            Spec.ConversationId = Step.Conversation;
            if (Step.bAttachImage)
            {
                // 1x1 PNG: the mock only checks that an image part reaches the provider.
                static const uint8 Png[] = { 0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01,
                    0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1F, 0x15, 0xC4, 0x89, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9C, 0x63,
                    0xF8, 0xCF, 0xC0, 0xF0, 0x1F, 0x00, 0x05, 0x00, 0x01, 0xFF, 0x89, 0x99, 0x3D, 0x1D, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82 };
                const FString ImagePath = TestDir(TEXT("reference.png"));
                FFileHelper::SaveArrayToFile(TArrayView<const uint8>(Png, UE_ARRAY_COUNT(Png)), *ImagePath);
                Spec.Attachments.Add(ImagePath);
            }
            if (Step.PanelAnswer != 0)
            {
                // No forced answer: the write stops at its question in the panel, and the test answers like the user.
                State->Probe = MakeShared<FMockWriteProbe>();
                IModularFeatures::Get().RegisterModularFeature(IUEAssistExtension::GetModularFeatureName(), State->Probe.Get());
                State->bAsked = false;
                UEAssist::SetConfirmOverrideForTests(TOptional<bool>());
            }
            State->CurrentTask = State->Orchestrator->Submit(Spec);
            State->StepStart = FPlatformTime::Seconds();
            return false;
        }

        if (Step.PanelAnswer != 0 && State->Orchestrator->GetPendingConfirmation().IsSet())
        {
            State->bAsked = true;
            const FString Shown = State->Orchestrator->GetPendingConfirmation()->Key();
            // An answer to another request (already replaced) is ignored; then the one on screen is answered.
            State->Orchestrator->AnswerConfirmation(Shown + TEXT("autre"), true);
            TestTrue(FString::Printf(TEXT("%s : réponse à une autre demande ignorée"), Step.Name), State->Orchestrator->GetPendingConfirmation().IsSet());
            State->Orchestrator->AnswerConfirmation(Shown, Step.PanelAnswer == 1);
            return false;
        }
        const FUEAssistTaskRecord* Record = State->Orchestrator->GetStore().Find(State->CurrentTask);
        const EUEAssistTaskStatus Status = Record ? Record->Status : EUEAssistTaskStatus::Failed;
        const bool bSettled = Status != EUEAssistTaskStatus::Queued && Status != EUEAssistTaskStatus::Running;
        if (!bSettled && FPlatformTime::Seconds() - State->StepStart < 120.0)
        {
            return false;
        }
        FString Text = Record ? Record->ResultSummary + TEXT(" ") + Record->LastError : FString();
        if (const TSharedPtr<FUEAssistProposal> Proposal = State->Orchestrator->GetProposal(State->CurrentTask))
        {
            Text += TEXT(" ") + Proposal->Describe(nullptr) + TEXT(" ") + UEAssist::Json::Serialize(Proposal->ToJson());
        }
        State->Report.Add(FString::Printf(TEXT("%s : %s | %s"), Step.Name, FUEAssistTaskStore::StatusLabel(Status), *Text.Left(600)));
        TestEqual(FString::Printf(TEXT("%s : état"), Step.Name), Status, Step.Expected);
        TestTrue(FString::Printf(TEXT("%s : contenu attendu (%s)"), Step.Name, Step.ExpectedText), Text.Contains(Step.ExpectedText));
        if (Status == EUEAssistTaskStatus::AwaitingApproval)
        {
            State->Orchestrator->RejectProposal(State->CurrentTask);
        }
        if (Step.PanelAnswer != 0 && State->Probe.IsValid())
        {
            const bool bApproved = Step.PanelAnswer == 1;
            TestTrue(FString::Printf(TEXT("%s : question posée dans le panneau"), Step.Name), State->bAsked);
            TestEqual(FString::Printf(TEXT("%s : valeur écrite seulement si acceptée"), Step.Name), State->Probe->Target->AgentMaxSteps, bApproved ? 42 : 1);
            TestEqual(FString::Printf(TEXT("%s : modifications à défaire"), Step.Name), State->Orchestrator->CountUndoableChanges(State->CurrentTask), bApproved ? 1 : 0);
            if (bApproved)
            {
                const FUEAssistToolResult Undo = State->Orchestrator->UndoTask(State->CurrentTask);
                TestTrue(FString::Printf(TEXT("%s : tâche défaite (%s)"), Step.Name, *Undo.Message), Undo.bSuccess && State->Probe->Target->AgentMaxSteps == 1);
            }
            IModularFeatures::Get().UnregisterModularFeature(IUEAssistExtension::GetModularFeatureName(), State->Probe.Get());
            State->Probe.Reset();
            UEAssist::SetConfirmOverrideForTests(true);
        }
        State->CurrentTask.Reset();
        ++State->Step;
        return false;
    }));
    return true;
}

#endif
