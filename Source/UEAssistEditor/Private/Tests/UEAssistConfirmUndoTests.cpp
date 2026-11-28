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

// Questions asked in the panel: no dialog, the first question is kept, only its exact text is approved, a pending
// question is not a refusal, and an agent write tool runs once, after the approval.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistConfirmInPanelTest, "UEAssist.Confirm.InPanel", ConfirmUndoTestFlags)
bool FUEAssistConfirmInPanelTest::RunTest(const FString& Parameters)
{
    using UEAssist::FConfirmInPanelScope;
    using UEAssist::FConfirmRequest;
    UEAssist::SetConfirmOverrideForTests(TOptional<bool>());
    const uint32 Refusals = UEAssist::GetRefusalCount();
    const FText Title = FText::FromString(TEXT("Déplacer un acteur"));
    const FText Move = FText::FromString(TEXT("Cube\nPosition (0,0,0) -> (100,0,0)"));
    const FText OtherMove = FText::FromString(TEXT("Cube\nPosition (5,0,0) -> (100,0,0)"));

    {
        const FConfirmInPanelScope Scope({});
        TestFalse(TEXT("Not approved: answered false, no dialog"), UEAssist::Confirm(Title, Move));
        TestFalse(TEXT("Second question"), UEAssist::Confirm(FText::FromString(TEXT("Autre")), Move));
        TestTrue(TEXT("First question kept"), Scope.GetPending().IsSet() && Scope.GetPending()->Title == Title.ToString() && Scope.GetPending()->Message == Move.ToString());
    }
    TestTrue(TEXT("A pending question is not a refusal"), UEAssist::GetRefusalCount() == Refusals);

    const FString Approved = FConfirmRequest{ Title.ToString(), Move.ToString() }.Key();
    {
        const FConfirmInPanelScope Scope({ Approved });
        TestTrue(TEXT("Exact request approved"), UEAssist::Confirm(Title, Move));
        TestFalse(TEXT("Approved request leaves nothing pending"), Scope.GetPending().IsSet());
        TestFalse(TEXT("Changed text asks again"), UEAssist::Confirm(Title, OtherMove));
        TestTrue(TEXT("The new text is the question"), Scope.GetPending().IsSet() && Scope.GetPending()->Message == OtherMove.ToString());
    }
    {
        const FConfirmInPanelScope Outer({ Approved });
        {
            const FConfirmInPanelScope Inner({});
            TestFalse(TEXT("Inner scope answers"), UEAssist::Confirm(Title, Move));
        }
        TestTrue(TEXT("Outer scope back after it"), UEAssist::Confirm(Title, Move));
    }
    {
        UEAssist::SetConfirmOverrideForTests(true);
        const FConfirmInPanelScope Scope({});
        TestTrue(TEXT("The test override answers first"), UEAssist::Confirm(Title, Move));
        TestFalse(TEXT("Nothing pending with the override"), Scope.GetPending().IsSet());
        UEAssist::SetConfirmOverrideForTests(TOptional<bool>());
    }

    FConfirmProbeExtension Probe;
    IModularFeatures::Get().RegisterModularFeature(IUEAssistExtension::GetModularFeatureName(), &Probe);
    {
        FUEAssistAgentTools Tools(MakeShared<FUEAssistToolRegistry>());
        TOptional<FConfirmRequest> Asked;
        bool bError = false;
        {
            const FConfirmInPanelScope Scope({});
            const FString Observation = Tools.Execute(TEXT("confirm_probe_write"), MakeShared<FJsonObject>(), bError);
            Asked = Scope.GetPending();
            TestTrue(FString::Printf(TEXT("Stopped at its question (%s)"), *Observation), Asked.IsSet() && bError && Probe.Writes == 0);
        }
        if (Asked.IsSet())
        {
            const FConfirmInPanelScope Scope({ Asked->Key() });
            const FString Observation = Tools.Execute(TEXT("confirm_probe_write"), MakeShared<FJsonObject>(), bError);
            TestTrue(FString::Printf(TEXT("Ran once after the approval (%s)"), *Observation), !bError && Probe.Writes == 1 && !Scope.GetPending().IsSet());
        }
    }
    IModularFeatures::Get().UnregisterModularFeature(IUEAssistExtension::GetModularFeatureName(), &Probe);
    return true;
}

// Undo of a task: its transactions are recorded by id, undone in one go only while they are the most recent ones; a
// later change of the user blocks it, transactions already undone are skipped, discarded ones block it.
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

    const FGuid Before = TopId();
    Change(10, TEXT("UE Assist : test 1"));
    Change(20, TEXT("UE Assist : test 2"));
    const TArray<FGuid> Task = NewSince(Before);
    TestEqual(TEXT("Two transactions recorded"), Task.Num(), 2);
    if (Task.Num() != 2)
    {
        return false;
    }
    TestTrue(TEXT("The last one is on top"), TopId() == Task.Last());
    FTaskState State = Inspect(Task);
    TestTrue(TEXT("Applied and on top"), State.Applied == 2 && State.bOnTop && State.Undone == 0 && State.Missing == 0);

    FString Message;
    Change(30, TEXT("Utilisateur"));
    TestEqual(TEXT("A later change blocks it"), UndoAll(Task, Message), 0);
    TestTrue(FString::Printf(TEXT("Nothing undone, said why (%s)"), *Message), Target->AgentMaxSteps == 30 && Message.Contains(TEXT("D'autres modifications")));

    TestTrue(TEXT("User undoes their change"), GEditor->UndoTransaction());
    TestEqual(TEXT("Whole task undone"), UndoAll(Task, Message), 2);
    TestEqual(TEXT("Back to the value before the task"), Target->AgentMaxSteps, 1);
    State = Inspect(Task);
    TestTrue(TEXT("Both undone"), State.Undone == 2 && State.Applied == 0);
    TestEqual(TEXT("Nothing left to undo"), UndoAll(Task, Message), 0);
    TestTrue(FString::Printf(TEXT("Already undone (%s)"), *Message), Message.Contains(TEXT("déjà défaites")));

    TestTrue(TEXT("Redo the first step"), GEditor->RedoTransaction());
    TestEqual(TEXT("Only the applied part is undone"), UndoAll(Task, Message), 1);
    TestEqual(TEXT("Back again"), Target->AgentMaxSteps, 1);

    Change(5, TEXT("Utilisateur 2"));
    State = Inspect(Task);
    TestEqual(TEXT("Undone then replaced by another change: discarded"), State.Missing, 2);
    TestEqual(TEXT("Discarded transactions block it"), UndoAll(Task, Message), 0);
    GEditor->UndoTransaction();
    Package->ClearDirtyFlag();
    return true;
}

#endif
