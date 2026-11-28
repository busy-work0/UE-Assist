#include "Editor.h"
#include "Extension/UEAssistExtension.h"
#include "Features/IModularFeatures.h"
#include "Misc/AutomationTest.h"
#include "Runtime/UEAssistConfirm.h"
#include "Runtime/UEAssistUndo.h"
#include "ScopedTransaction.h"
#include "Tools/UEAssistAgentTools.h"
#include "Tools/UEAssistToolRegistry.h"
#include "UEAssistSettings.h"
#include "UObject/Package.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
    constexpr EAutomationTestFlags ConfirmUndoTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter;

    // One write tool that counts its runs: what an agent tool does before its confirmation must change nothing.
    class FConfirmProbeExtension final : public IUEAssistExtension
    {
    public:
        virtual FString GetExtensionName() const override { return TEXT("confirm-probe"); }
        virtual FString GetExtensionVersion() const override { return TEXT("1.0"); }
        virtual TArray<FUEAssistExtensionTool> GetAgentTools() const override
        {
            FUEAssistExtensionTool Write;
            Write.Spec.Name = TEXT("confirm_probe_write");
            Write.Spec.Description = TEXT("Write.");
            Write.Spec.bWrites = true;
            int32* Counter = &Writes;
            Write.Execute = [Counter](const TSharedPtr<FJsonObject>&, bool& bOutError) { ++*Counter; bOutError = false; return FString(TEXT("written")); };
            return { Write };
        }
        mutable int32 Writes = 0;
    };
}

// Questions asked in the panel: no dialog, the first question is kept, only its exact text in its level is approved, a
// pending question is not a refusal, and an agent write tool runs once, after the approval, with its whole text shown.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistConfirmInPanelTest, "UEAssist.Confirm.InPanel", ConfirmUndoTestFlags)
bool FUEAssistConfirmInPanelTest::RunTest(const FString& Parameters)
{
    using UEAssist::FConfirmInPanelScope;
    using UEAssist::FConfirmRequest;
    UEAssist::SetConfirmOverrideForTests(TOptional<bool>());
    const uint32 Refusals = UEAssist::GetRefusalCount();
    const FString Level = TEXT("/Game/Maps/Sandbox");
    const FText Title = FText::FromString(TEXT("Déplacer un acteur"));
    const FText Move = FText::FromString(TEXT("Cube\nPosition (0,0,0) -> (100,0,0)"));
    const FText OtherMove = FText::FromString(TEXT("Cube\nPosition (5,0,0) -> (100,0,0)"));

    {
        FConfirmInPanelScope Scope({}, Level);
        TestFalse(TEXT("Nothing asked yet"), Scope.WasAsked());
        TestFalse(TEXT("Not approved: answered false, no dialog"), UEAssist::Confirm(Title, Move));
        TestFalse(TEXT("Second question"), UEAssist::Confirm(FText::FromString(TEXT("Autre")), Move));
        TestTrue(TEXT("First question kept, with its level"), Scope.GetPending().IsSet() && Scope.GetPending()->Title == Title.ToString()
            && Scope.GetPending()->Message == Move.ToString() && Scope.GetPending()->Level == Level && Scope.WasAsked());
    }
    TestTrue(TEXT("A pending question is not a refusal"), UEAssist::GetRefusalCount() == Refusals);

    const FString Approved = FConfirmRequest{ Title.ToString(), Move.ToString(), Level }.Key();
    {
        FConfirmInPanelScope Scope({ Approved }, Level);
        TestTrue(TEXT("Exact request approved"), UEAssist::Confirm(Title, Move));
        TestFalse(TEXT("Approved request leaves nothing pending"), Scope.GetPending().IsSet());
        TestFalse(TEXT("Changed text asks again"), UEAssist::Confirm(Title, OtherMove));
        TestTrue(TEXT("The new text is the question"), Scope.GetPending().IsSet() && Scope.GetPending()->Message == OtherMove.ToString());
    }
    {
        FConfirmInPanelScope Scope({ Approved }, TEXT("/Game/Maps/Other"));
        TestFalse(TEXT("Same text in another level asks again"), UEAssist::Confirm(Title, Move));
    }
    {
        FConfirmInPanelScope Outer({ Approved }, Level);
        {
            FConfirmInPanelScope Inner({}, Level);
            TestFalse(TEXT("Inner scope answers"), UEAssist::Confirm(Title, Move));
        }
        TestTrue(TEXT("Outer scope back after it"), UEAssist::Confirm(Title, Move));
    }
    {
        UEAssist::SetConfirmOverrideForTests(true);
        FConfirmInPanelScope Scope({}, Level);
        TestTrue(TEXT("The test override answers first"), UEAssist::Confirm(Title, Move));
        TestFalse(TEXT("Nothing pending with the override"), Scope.GetPending().IsSet());
        UEAssist::SetConfirmOverrideForTests(TOptional<bool>());
    }

    // Undo history commands are not the agent's: they would undo the user's own changes.
    TestTrue(TEXT("TRANSACTION UNDO blocked"), FUEAssistAgentTools::IsBlockedConsoleCommand(TEXT("TRANSACTION UNDO")));
    TestTrue(TEXT("transaction redo blocked"), FUEAssistAgentTools::IsBlockedConsoleCommand(TEXT("  transaction redo")));

    FConfirmProbeExtension Probe;
    IModularFeatures::Get().RegisterModularFeature(IUEAssistExtension::GetModularFeatureName(), &Probe);
    {
        FUEAssistAgentTools Tools(MakeShared<FUEAssistToolRegistry>());
        // A long argument is shown whole: what the user approves is exactly what runs.
        const TSharedRef<FJsonObject> Args = MakeShared<FJsonObject>();
        const FString Long = FString::ChrN(6000, TEXT('a')) + TEXT("END_OF_ARGUMENT");
        Args->SetStringField(TEXT("text"), Long);
        TOptional<FConfirmRequest> Asked;
        bool bError = false;
        {
            FConfirmInPanelScope Scope({}, Level);
            const FString Observation = Tools.Execute(TEXT("confirm_probe_write"), Args, bError);
            Asked = Scope.GetPending();
            TestTrue(FString::Printf(TEXT("Stopped at its question (%s)"), *Observation), Asked.IsSet() && bError && Probe.Writes == 0);
            TestTrue(TEXT("Whole call shown"), Asked.IsSet() && Asked->Message.Contains(TEXT("END_OF_ARGUMENT")));
        }
        if (Asked.IsSet())
        {
            FConfirmInPanelScope Scope({ Asked->Key() }, Level);
            const FString Observation = Tools.Execute(TEXT("confirm_probe_write"), Args, bError);
            TestTrue(FString::Printf(TEXT("Ran once after the approval (%s)"), *Observation), !bError && Probe.Writes == 1 && !Scope.GetPending().IsSet());
        }
    }
    IModularFeatures::Get().UnregisterModularFeature(IUEAssistExtension::GetModularFeatureName(), &Probe);
    return true;
}

// Undo of a task: the transactions an action finalizes are recorded (never an undo or redo made meanwhile), undone in one
// go only while they are the most recent ones; a later change of the user blocks it, transactions already undone are
// skipped, discarded ones block it.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistUndoTaskTest, "UEAssist.Undo.TaskBlock", ConfirmUndoTestFlags)
bool FUEAssistUndoTaskTest::RunTest(const FString& Parameters)
{
    using namespace UEAssist::Undo;
    if (!GEditor || !GEditor->Trans)
    {
        AddInfo(TEXT("Pas de tampon d'annulation : test ignoré."));
        return true;
    }
    // A private package: never the open level, never saved.
    UPackage* Package = CreatePackage(TEXT("/Temp/UEAssistUndoTest"));
    UUEAssistSettings* Target = NewObject<UUEAssistSettings>(Package, NAME_None, RF_Transactional);
    Target->AgentMaxSteps = 1;
    auto Change = [Target](int32 Value, const TCHAR* Title)
    {
        const FScopedTransaction Transaction(FText::FromString(Title));
        Target->Modify();
        Target->AgentMaxSteps = Value;
    };

    // An undo during the action (Ctrl+Z, a console command) creates no transaction: nothing of the user's is recorded.
    Change(7, TEXT("Utilisateur avant"));
    {
        FRecorder Recorder;
        GEditor->UndoTransaction();
        TestEqual(TEXT("Undo during the action not recorded"), Recorder.Finish().Num(), 0);
    }
    GEditor->RedoTransaction();
    TestEqual(TEXT("User change back"), Target->AgentMaxSteps, 7);

    TArray<FGuid> Task;
    {
        FRecorder Recorder;
        Change(10, TEXT("UE Assist : test 1"));
        Change(20, TEXT("UE Assist : test 2"));
        Task = Recorder.Finish();
    }
    TestEqual(TEXT("Two transactions recorded"), Task.Num(), 2);
    if (Task.Num() != 2)
    {
        return false;
    }
    FTaskState State = Inspect(Task);
    TestTrue(TEXT("Applied and on top"), State.CanUndoAll() && State.Applied == 2 && State.Undone == 0 && State.Missing == 0);
    TestEqual(TEXT("Duplicates count once"), Inspect({ Task[0], Task[1], Task[1] }).Applied, 2);

    FString Message;
    Change(30, TEXT("Utilisateur"));
    TestFalse(TEXT("Not undoable under a later change"), Inspect(Task).CanUndoAll());
    TestEqual(TEXT("A later change blocks it"), UndoAll(Task, Message), 0);
    TestTrue(FString::Printf(TEXT("Nothing undone, said why (%s)"), *Message), Target->AgentMaxSteps == 30 && Message.Contains(TEXT("D'autres modifications")));

    TestTrue(TEXT("User undoes their change"), GEditor->UndoTransaction());
    TestEqual(TEXT("Whole task undone"), UndoAll(Task, Message), 2);
    TestEqual(TEXT("Back to the value before the task"), Target->AgentMaxSteps, 7);
    State = Inspect(Task);
    TestTrue(TEXT("Both undone"), State.Undone == 2 && State.Applied == 0);
    TestEqual(TEXT("Nothing left to undo"), UndoAll(Task, Message), 0);
    TestTrue(FString::Printf(TEXT("Already undone (%s)"), *Message), Message.Contains(TEXT("déjà défaites")));

    TestTrue(TEXT("Redo the first step"), GEditor->RedoTransaction());
    TestEqual(TEXT("Only the applied part is undone"), UndoAll(Task, Message), 1);
    TestEqual(TEXT("Back again"), Target->AgentMaxSteps, 7);

    Change(5, TEXT("Utilisateur 2"));
    State = Inspect(Task);
    TestEqual(TEXT("Undone then replaced by another change: discarded"), State.Missing, 2);
    TestEqual(TEXT("Discarded transactions block it"), UndoAll(Task, Message), 0);
    GEditor->UndoTransaction();
    GEditor->UndoTransaction();
    Package->ClearDirtyFlag();
    return true;
}

#endif
