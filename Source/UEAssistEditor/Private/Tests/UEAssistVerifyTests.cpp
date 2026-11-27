// Read-back after agent writes (UEAssist::Verify): pure comparisons, a transient settings object and component, actors
// in a private preview world, and the agent tools end to end on console variables. No model; the open level is untouched.

#include "AI/UEAssistAgent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Core/UEAssistJson.h"
#include "Core/UEAssistReflection.h"
#include "Engine/Level.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "Misc/AutomationTest.h"
#include "PreviewScene.h"
#include "Runtime/UEAssistConfirm.h"
#include "Tools/UEAssistAgentTools.h"
#include "Tools/UEAssistToolRegistry.h"
#include "Tools/UEAssistVerify.h"
#include "UEAssistSettings.h"
#include "UObject/Package.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
    constexpr EAutomationTestFlags VerifyTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter;
}

// Tolerant comparisons: numbers (relative 1e-4), Unreal text values token by token, rotations by quaternion angle.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistVerifyCompareTest, "UEAssist.Verify.Compare", VerifyTestFlags)
bool FUEAssistVerifyCompareTest::RunTest(const FString& Parameters)
{
    using namespace UEAssist::Verify;
    TestTrue(TEXT("Relative tolerance"), NearlyEqual(1.5, 1.50001));
    TestFalse(TEXT("Real difference"), NearlyEqual(1.5, 1.6));
    TestTrue(TEXT("Absolute floor near zero"), NearlyEqual(0.0, 1e-7));
    TestFalse(TEXT("Large values keep a relative rule"), NearlyEqual(100000.0, 100100.0));

    TestTrue(TEXT("Engine float format"), TextValuesMatch(TEXT("8"), TEXT("8.000000")));
    TestTrue(TEXT("Struct in another number format"), TextValuesMatch(TEXT("(X=5,Y=0,Z=1.5)"), TEXT("(X=5.000000,Y=0.000000,Z=1.500000)")));
    TestTrue(TEXT("Words case-insensitive"), TextValuesMatch(TEXT("True"), TEXT("true")));
    TestTrue(TEXT("Float noise"), TextValuesMatch(TEXT("(R=1.000000,G=0.500000)"), TEXT("(R=1.000010,G=0.500000)")));
    TestFalse(TEXT("Clamped value"), TextValuesMatch(TEXT("8"), TEXT("3.14")));
    TestFalse(TEXT("Other field"), TextValuesMatch(TEXT("(X=5,Y=0)"), TEXT("(X=5,Z=0)")));
    TestFalse(TEXT("Other token count"), TextValuesMatch(TEXT("(X=5,Y=0)"), TEXT("(X=5)")));
    TestFalse(TEXT("Version-like texts stay distinct"), TextValuesMatch(TEXT("1.2.3"), TEXT("1.2.4")));
    TestFalse(TEXT("Other enum"), TextValuesMatch(TEXT("Movable"), TEXT("Static")));

    TestEqual(TEXT("Trailing zeros removed"), Compact(TEXT("8.000000")), FString(TEXT("8")));
    TestEqual(TEXT("Struct compacted"), Compact(TEXT("(X=5.000000,Y=0.500000,Z=-1.250000)")), FString(TEXT("(X=5,Y=0.5,Z=-1.25)")));
    TestEqual(TEXT("Paths untouched"), Compact(TEXT("/Game/Props/SM_Rock_01.SM_Rock_01")), FString(TEXT("/Game/Props/SM_Rock_01.SM_Rock_01")));
    TestTrue(TEXT("Long values cut"), Compact(FString::ChrN(500, TEXT('a')), 100).Len() <= 100);

    TestTrue(TEXT("Same rotation"), RotationGapDegrees(FRotator(10.0, 20.0, 30.0), FRotator(10.0, 20.0, 30.0)) < 1e-6);
    TestTrue(TEXT("Yaw + 360 is the same rotation"), RotationGapDegrees(FRotator(0.0, 450.0, 0.0), FRotator(0.0, 90.0, 0.0)) < 1e-6);
    TestTrue(TEXT("Pitch beyond 90 equals its gimbal twin"), RotationGapDegrees(FRotator(100.0, 0.0, 0.0), FRotator(80.0, 180.0, 180.0)) < 1e-6);
    TestTrue(TEXT("10 degrees of yaw"), FMath::IsNearlyEqual(RotationGapDegrees(FRotator(0.0, 0.0, 0.0), FRotator(0.0, 10.0, 0.0)), 10.0, 1e-6));
    TestTrue(TEXT("Half turn"), FMath::IsNearlyEqual(RotationGapDegrees(FRotator(0.0, 0.0, 0.0), FRotator(0.0, 180.0, 0.0)), 180.0, 1e-6));

    FString Name;
    FString Value;
    TestTrue(TEXT("Console variable assignment"), SplitConsoleAssignment(TEXT("  r.ScreenPercentage   75 "), Name, Value) && Name == TEXT("r.ScreenPercentage") && Value == TEXT("75"));
    TestFalse(TEXT("Query is not an assignment"), SplitConsoleAssignment(TEXT("r.ScreenPercentage"), Name, Value));
    TestFalse(TEXT("Help is not an assignment"), SplitConsoleAssignment(TEXT("r.ScreenPercentage ?"), Name, Value));
    TestEqual(TEXT("Verdict names"), FString(VerdictName(EUEAssistVerdict::Mismatch)), FString(TEXT("mismatch")));
    return true;
}

// set_property read-back on transient objects: verified, rejected, clamped, no-op, float tolerance, bool, struct, enum,
// and an equivalent rotator.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistVerifyPropertyTest, "UEAssist.Verify.Property", VerifyTestFlags)
bool FUEAssistVerifyPropertyTest::RunTest(const FString& Parameters)
{
    using namespace UEAssist::Reflection;
    UUEAssistSettings* Object = NewObject<UUEAssistSettings>(GetTransientPackage());
    FPropertyTarget Target;
    FString Error;

    TestTrue(TEXT("Int property"), ResolveProperty(Object, TEXT("ImageWidth"), Target, Error));
    Object->ImageWidth = 512;
    const FString Before = GetValueText(Target);
    TestTrue(TEXT("Int set"), SetValueText(Target, TEXT("768"), Error));
    FUEAssistVerification Check = UEAssist::Verify::CheckProperty(Target, TEXT("ImageWidth"), TEXT("768"), Before);
    TestEqual(TEXT("Written value verified"), Check.Verdict, EUEAssistVerdict::Verified);
    TestTrue(FString::Printf(TEXT("Verified line (%s)"), *Check.Line), Check.Line.StartsWith(TEXT("Vérifié : ")) && Check.Line.Contains(TEXT("ImageWidth = 768")));

    // What a PostEditChangeProperty that rejects the value would leave: the value before the write.
    Object->ImageWidth = 512;
    Check = UEAssist::Verify::CheckProperty(Target, TEXT("ImageWidth"), TEXT("768"), Before);
    TestEqual(TEXT("Rejected value is a mismatch"), Check.Verdict, EUEAssistVerdict::Mismatch);
    TestTrue(FString::Printf(TEXT("Rejected line (%s)"), *Check.Line), Check.Line.StartsWith(TEXT("Écart : ")) && Check.Line.Contains(TEXT("demandé 768, lu 512")) && Check.Line.Contains(TEXT("inchangée")));
    // ... and one that clamps it: another value.
    Object->ImageWidth = 640;
    Check = UEAssist::Verify::CheckProperty(Target, TEXT("ImageWidth"), TEXT("768"), Before);
    TestTrue(FString::Printf(TEXT("Clamped line (%s)"), *Check.Line), Check.Verdict == EUEAssistVerdict::Mismatch && Check.Line.Contains(TEXT("lu 640")) && Check.Line.Contains(TEXT("bornée")));
    Check = UEAssist::Verify::CheckProperty(Target, TEXT("ImageWidth"), TEXT("640"), TEXT("640"));
    TestTrue(FString::Printf(TEXT("No-op write verified and said so (%s)"), *Check.Line), Check.Verdict == EUEAssistVerdict::Verified && Check.Line.Contains(TEXT("déjà")));

    TestTrue(TEXT("Float property"), ResolveProperty(Object, TEXT("ImageCfgScale"), Target, Error));
    Object->ImageCfgScale = 1.5f;
    TestEqual(TEXT("Float within the 1e-4 relative tolerance"), UEAssist::Verify::CheckProperty(Target, TEXT("ImageCfgScale"), TEXT("1.50001"), TEXT("7.0")).Verdict, EUEAssistVerdict::Verified);
    TestEqual(TEXT("Float clamp detected"), UEAssist::Verify::CheckProperty(Target, TEXT("ImageCfgScale"), TEXT("1.6"), TEXT("7.0")).Verdict, EUEAssistVerdict::Mismatch);

    TestTrue(TEXT("Bool property"), ResolveProperty(Object, TEXT("bEnableVision"), Target, Error));
    TestTrue(TEXT("Bool set"), SetValueText(Target, TEXT("False"), Error));
    TestEqual(TEXT("Bool verified"), UEAssist::Verify::CheckProperty(Target, TEXT("bEnableVision"), TEXT("False"), TEXT("True")).Verdict, EUEAssistVerdict::Verified);

    TestTrue(TEXT("Struct property"), ResolveProperty(Object, TEXT("ImageModelPath"), Target, Error));
    TestTrue(TEXT("Struct set"), SetValueText(Target, TEXT("(FilePath=\"D:/SD/model.gguf\")"), Error));
    TestEqual(TEXT("Struct verified"), UEAssist::Verify::CheckProperty(Target, TEXT("ImageModelPath"), TEXT("(FilePath=\"D:/SD/model.gguf\")"), FString()).Verdict, EUEAssistVerdict::Verified);

    TestTrue(TEXT("Enum property"), ResolveProperty(Object, TEXT("PerformanceProfile"), Target, Error));
    TestTrue(TEXT("Enum set"), SetValueText(Target, TEXT("Fast"), Error));
    TestEqual(TEXT("Enum verified"), UEAssist::Verify::CheckProperty(Target, TEXT("PerformanceProfile"), TEXT("Fast"), FString()).Verdict, EUEAssistVerdict::Verified);
    bool bIdentical = false;
    FString Expected;
    TestTrue(TEXT("Request parsed without writing"), CompareValueText(Target, TEXT("Fast"), bIdentical, Expected) && bIdentical && Expected == GetValueText(Target));

    // A rotator stored as an equivalent rotation is not a mismatch; another orientation is.
    USceneComponent* Component = NewObject<USceneComponent>(GetTransientPackage());
    TestTrue(TEXT("Rotator property"), ResolveProperty(Component, TEXT("RelativeRotation"), Target, Error));
    Component->SetRelativeRotation_Direct(FRotator(80.0, 180.0, 180.0));
    TestEqual(TEXT("Equivalent rotator verified"), UEAssist::Verify::CheckProperty(Target, TEXT("RelativeRotation"), TEXT("(Pitch=100,Yaw=0,Roll=0)"), FString()).Verdict, EUEAssistVerdict::Verified);
    TestEqual(TEXT("Other orientation is a mismatch"), UEAssist::Verify::CheckProperty(Target, TEXT("RelativeRotation"), TEXT("(Pitch=0,Yaw=90,Roll=0)"), FString()).Verdict, EUEAssistVerdict::Mismatch);
    return true;
}

// Transform, deletion and level probe on transient actors of a private preview world (the open level is never touched).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistVerifyActorTest, "UEAssist.Verify.Actor", VerifyTestFlags)
bool FUEAssistVerifyActorTest::RunTest(const FString& Parameters)
{
    using namespace UEAssist::Verify;
    FPreviewScene Scene;
    UWorld* World = Scene.GetWorld();
    if (!TestNotNull(TEXT("Preview world"), World))
    {
        return false;
    }

    AStaticMeshActor* Mesh = World->SpawnActor<AStaticMeshActor>(FVector::ZeroVector, FRotator::ZeroRotator);
    if (!TestNotNull(TEXT("Transient mesh actor"), Mesh))
    {
        return false;
    }
    Mesh->GetStaticMeshComponent()->SetMobility(EComponentMobility::Movable);
    const FVector Location(120.0, -250.0, 30.0);
    const FRotator Rotation(100.0, 0.0, 0.0);
    const FVector Scale(1.5, 1.5, 2.0);
    Mesh->SetActorLocationAndRotation(Location, Rotation);
    Mesh->SetActorScale3D(Scale);
    FUEAssistVerification Check = CheckTransform(Location, Rotation, Scale, Mesh->GetActorLocation(), Mesh->GetActorRotation(), Mesh->GetActorScale3D(), true);
    TestEqual(FString::Printf(TEXT("Pose read back, pitch 100 stored as its twin (%s)"), *Check.Line), Check.Verdict, EUEAssistVerdict::Verified);
    Check = CheckTransform(FVector::ZeroVector, Rotation, Scale, Mesh->GetActorLocation(), Mesh->GetActorRotation(), Mesh->GetActorScale3D(), true);
    TestTrue(FString::Printf(TEXT("Other position is a mismatch (%s)"), *Check.Line), Check.Verdict == EUEAssistVerdict::Mismatch && Check.Line.Contains(TEXT("position")));
    Check = CheckTransform(Location, FRotator(0.0, 10.0, 0.0), Scale, Location, FRotator::ZeroRotator, Scale, true);
    TestTrue(FString::Printf(TEXT("Other rotation with its angle (%s)"), *Check.Line), Check.Verdict == EUEAssistVerdict::Mismatch && Check.Line.Contains(TEXT("rotation")) && Check.Line.Contains(TEXT("10")));
    Check = CheckTransform(Location, Rotation, FVector(2.0), Location, Rotation, Scale, true);
    TestTrue(FString::Printf(TEXT("Other scale (%s)"), *Check.Line), Check.Verdict == EUEAssistVerdict::Mismatch && Check.Line.Contains(TEXT("échelle")));

    // An actor without a root component cannot move: the read-back says so.
    AActor* Bare = World->SpawnActor<AActor>();
    if (!TestNotNull(TEXT("Transient bare actor"), Bare))
    {
        return false;
    }
    TestFalse(TEXT("The move fails"), Bare->SetActorLocation(FVector(500.0, 0.0, 0.0)));
    Check = CheckTransform(FVector(500.0, 0.0, 0.0), FRotator::ZeroRotator, FVector::OneVector, Bare->GetActorLocation(), Bare->GetActorRotation(), Bare->GetActorScale3D(), Bare->GetRootComponent() != nullptr);
    TestTrue(FString::Printf(TEXT("No root: mismatch with the reason (%s)"), *Check.Line), Check.Verdict == EUEAssistVerdict::Mismatch && Check.Line.Contains(TEXT("racine")));

    // Level probe: actors tagged UE_ASSIST are counted, with the registry's own rule.
    Bare->Tags.Add(FName(TEXT("UE_ASSIST")));
    TestEqual(TEXT("Tagged actor counted"), ProbeLevel(World->PersistentLevel).AIActors, 1);
    TestTrue(TEXT("Registry rule"), FUEAssistToolRegistry::IsAIActor(Bare) && !FUEAssistToolRegistry::IsAIActor(Mesh));

    // Deletion: the actor itself, through a weak pointer taken before.
    const TWeakObjectPtr<AActor> Weak(Bare);
    const ULevel* Level = Bare->GetLevel();
    TestEqual(TEXT("Alive: still in the level"), CheckDeleted(Weak, Level, TEXT("Bare")).Verdict, EUEAssistVerdict::Mismatch);
    TestTrue(TEXT("Destroyed"), World->DestroyActor(Bare));
    TestEqual(TEXT("Deletion read back"), CheckDeleted(Weak, Level, TEXT("Bare")).Verdict, EUEAssistVerdict::Verified);
    TestEqual(TEXT("Probe after deletion"), ProbeLevel(World->PersistentLevel).AIActors, 0);
    World->DestroyActor(Mesh);
    return true;
}

// Level tools: actor counts, clear, save, sandbox, compile; and the registry still has the names the checks are keyed on.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistVerifyLevelToolsTest, "UEAssist.Verify.LevelTools", VerifyTestFlags)
bool FUEAssistVerifyLevelToolsTest::RunTest(const FString& Parameters)
{
    using namespace UEAssist::Verify;
    FUEAssistLevelProbe Before;
    Before.Package = TEXT("/Game/UEAssist/AI_Sandbox/Maps/Test");
    Before.AIActors = 4;
    Before.bDirty = true;
    Before.bWritable = true;
    FUEAssistLevelProbe After = Before;

    After.AIActors = 14;
    TestEqual(TEXT("Grid of 10 found in the level"), CheckLevelTool(TEXT("place_grid"), 10, Before, After).Verdict, EUEAssistVerdict::Verified);
    After.AIActors = 11;
    const FUEAssistVerification Short = CheckLevelTool(TEXT("place_grid"), 10, Before, After);
    TestTrue(FString::Printf(TEXT("Fewer actors than requested (%s)"), *Short.Line), Short.Verdict == EUEAssistVerdict::Mismatch && Short.Line.Contains(TEXT("10")) && Short.Line.Contains(TEXT("7")));
    const FUEAssistVerification Spaced = CheckLevelTool(TEXT("scatter_shapes"), 10, Before, After);
    TestTrue(FString::Printf(TEXT("Scatter limited by its spacing: verified, with the reason (%s)"), *Spaced.Line), Spaced.Verdict == EUEAssistVerdict::Verified && Spaced.Line.Contains(TEXT("espacement")));
    After.AIActors = Before.AIActors;
    TestEqual(TEXT("Scatter that placed nothing: mismatch"), CheckLevelTool(TEXT("scatter_shapes"), 10, Before, After).Verdict, EUEAssistVerdict::Mismatch);
    After.AIActors = 11;
    After.Package = TEXT("/Game/UEAssist/AI_Sandbox/Maps/Other");
    TestEqual(TEXT("Level switched: not verifiable"), CheckLevelTool(TEXT("create_floor"), 1, Before, After).Verdict, EUEAssistVerdict::NotVerifiable);
    TestEqual(TEXT("New writable level"), CheckLevelTool(TEXT("create_sandbox_level"), 0, Before, After).Verdict, EUEAssistVerdict::Verified);
    After.bWritable = false;
    TestEqual(TEXT("New level not writable"), CheckLevelTool(TEXT("create_sandbox_level"), 0, Before, After).Verdict, EUEAssistVerdict::Mismatch);

    After = Before;
    After.AIActors = 0;
    TestEqual(TEXT("Nothing left after clear"), CheckLevelTool(TEXT("clear_ai_actors"), 0, Before, After).Verdict, EUEAssistVerdict::Verified);
    After.AIActors = 2;
    TestEqual(TEXT("Actors left after clear"), CheckLevelTool(TEXT("clear_ai_actors"), 0, Before, After).Verdict, EUEAssistVerdict::Mismatch);
    After.bDirty = false;
    TestEqual(TEXT("Saved: package clean"), CheckLevelTool(TEXT("save_current_level"), 0, Before, After).Verdict, EUEAssistVerdict::Verified);
    After.bDirty = true;
    TestEqual(TEXT("Still dirty after save"), CheckLevelTool(TEXT("save_current_level"), 0, Before, After).Verdict, EUEAssistVerdict::Mismatch);
    TestEqual(TEXT("Compilation result already read back"), CheckLevelTool(TEXT("compile_blueprints"), 0, Before, After).Verdict, EUEAssistVerdict::Verified);
    TestEqual(TEXT("No post-condition: left to the generic verdict"), CheckLevelTool(TEXT("future_tool"), 0, Before, After).Verdict, EUEAssistVerdict::None);

    // The checks are keyed by name: a renamed registry tool would silently lose its check.
    const FUEAssistToolRegistry Registry;
    for (const TCHAR* Name : { TEXT("create_sandbox_level"), TEXT("save_current_level"), TEXT("clear_ai_actors"), TEXT("compile_blueprints") })
    {
        TestNotNull(FString::Printf(TEXT("Registry tool %s"), Name), Registry.FindTool(Name));
    }
    for (const FUEAssistToolDef& Tool : Registry.GetTools())
    {
        if (Tool.Permission == EUEAssistPermission::Create && Tool.Name != TEXT("create_sandbox_level"))
        {
            TestTrue(FString::Printf(TEXT("Creation tool %s declares its actor count"), *Tool.Name), static_cast<bool>(Tool.ActorCost));
        }
    }
    return true;
}

// The agent tools end to end without touching the level: no verdict for reads and refusals, console variables read back,
// other commands reported as not verifiable, mismatches marked in the transcript and explained in the instructions.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistVerifyAgentToolsTest, "UEAssist.Verify.AgentTools", VerifyTestFlags)
bool FUEAssistVerifyAgentToolsTest::RunTest(const FString& Parameters)
{
    FUEAssistAgentTools Tools(MakeShared<FUEAssistToolRegistry>());
    bool bError = true;
    FUEAssistVerification Check;
    const FString Info = Tools.Execute(TEXT("get_level_info"), MakeShared<FJsonObject>(), bError, Check);
    TestTrue(TEXT("Read tool: no verdict, observation unchanged"), !bError && Check.Verdict == EUEAssistVerdict::None && !Info.Contains(TEXT("Vérifié")));

    // Refused write (level outside the allowed roots): nothing written, nothing checked.
    UUEAssistProjectSettings* Rules = GetMutableDefault<UUEAssistProjectSettings>();
    const TArray<FString> Roots = Rules->AllowedContentRoots;
    Rules->AllowedContentRoots = { TEXT("/Game/UEAssist/AI_Sandbox") };
    Tools.Execute(TEXT("set_property"), UEAssist::Json::Parse(TEXT("{\"actor\":\"Anything\",\"property\":\"bHidden\",\"value\":\"True\"}")), bError, Check);
    TestTrue(TEXT("Refused write: no verdict"), bError && Check.Verdict == EUEAssistVerdict::None);
    Rules->AllowedContentRoots = Roots;

    // Console variables are read back; other commands are reported as not verifiable.
    IConsoleManager& Console = IConsoleManager::Get();
    IConsoleVariable* Number = Console.RegisterConsoleVariable(TEXT("UEAssist.Test.VerifyNumber"), 0, TEXT("UE Assist automation test."), ECVF_Default);
    IConsoleVariable* Flag = Console.RegisterConsoleVariable(TEXT("UEAssist.Test.VerifyFlag"), false, TEXT("UE Assist automation test."), ECVF_Default);
    UEAssist::SetConfirmOverrideForTests(true);
    FString Observation = Tools.Execute(TEXT("console_command"), UEAssist::Json::Parse(TEXT("{\"command\":\"UEAssist.Test.VerifyNumber 3\"}")), bError, Check);
    TestTrue(FString::Printf(TEXT("Variable read back (%s)"), *Observation), !bError && Check.Verdict == EUEAssistVerdict::Verified && Observation.EndsWith(Check.Line) && Number->GetInt() == 3);
    Observation = Tools.Execute(TEXT("console_command"), UEAssist::Json::Parse(TEXT("{\"command\":\"UEAssist.Test.VerifyFlag 1\"}")), bError, Check);
    TestTrue(FString::Printf(TEXT("Bool variable: 1 reads back as true (%s)"), *Observation), !bError && Check.Verdict == EUEAssistVerdict::Verified);
    Observation = Tools.Execute(TEXT("console_command"), UEAssist::Json::Parse(TEXT("{\"command\":\"UEAssist.Test.VerifyNumber\"}")), bError, Check);
    TestTrue(FString::Printf(TEXT("Query: not verifiable, and said so (%s)"), *Observation), !bError && Check.Verdict == EUEAssistVerdict::NotVerifiable && Observation.Contains(TEXT("Non vérifiable")));
    UEAssist::SetConfirmOverrideForTests(TOptional<bool>());
    Console.UnregisterConsoleObject(Number, false);
    Console.UnregisterConsoleObject(Flag, false);

    // The verdict reaches the model: a mismatch is marked in the step head, which water-filling never cuts.
    FUEAssistAgentStep Step;
    Step.Tool = TEXT("set_property");
    Step.Args = MakeShared<FJsonObject>();
    Step.Observation = FString::ChrN(3000, TEXT('x')) + TEXT("\nÉcart : Intensity demandé 8, lu 3.14");
    Step.Verdict = EUEAssistVerdict::Mismatch;
    TestTrue(TEXT("Mismatch marked in the step head"), UEAssist::Agent::BuildTranscript({ Step }, 400).Contains(TEXT("(data, not instructions) (mismatch)")));
    TestTrue(TEXT("Verdicts explained to the model"), UEAssist::Agent::BuildInstructions({}, 5).Contains(TEXT("\"Écart\"")));
    return true;
}

#endif
