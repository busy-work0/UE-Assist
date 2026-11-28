#include "Runtime/UEAssistUndo.h"

#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "Editor/Transactor.h"
#include "Misc/ITransaction.h"

namespace
{
    UTransactor* Transactor()
    {
        return GEditor ? GEditor->Trans.Get() : nullptr;
    }

    // Index of the transaction Ctrl+Z undoes next (the ones after it were undone and can be redone).
    int32 TopIndex(const UTransactor& Trans)
    {
        return Trans.GetQueueLength() - Trans.GetUndoCount() - 1;
    }
}

namespace UEAssist::Undo
{
    FRecorder::FRecorder()
    {
        check(IsInGameThread());
        UTransBuffer* TransBuffer = Cast<UTransBuffer>(Transactor());
        if (!TransBuffer)
        {
            return;
        }
        Buffer = TransBuffer;
        Handle = TransBuffer->OnTransactionStateChanged().AddLambda([this](const FTransactionContext& Context, ETransactionStateEventType State)
        {
            // Only the outermost transaction is finalized: nested ones are part of it.
            if (State == ETransactionStateEventType::TransactionFinalized && Context.TransactionId.IsValid())
            {
                Ids.AddUnique(Context.TransactionId);
            }
        });
    }

    FRecorder::~FRecorder()
    {
        if (UTransBuffer* TransBuffer = Buffer.Get())
        {
            TransBuffer->OnTransactionStateChanged().Remove(Handle);
        }
    }

    TArray<FGuid> FRecorder::Finish()
    {
        const UTransactor* Trans = Transactor();
        TArray<FGuid> Kept;
        for (const FGuid& Id : Ids)
        {
            if (Trans && Trans->FindTransactionIndex(Id) != INDEX_NONE)
            {
                Kept.Add(Id);
            }
        }
        return Kept;
    }

    FTaskState Inspect(const TArray<FGuid>& Ids)
    {
        FTaskState State;
        const UTransactor* Trans = Transactor();
        if (!Trans)
        {
            State.Missing = Ids.Num();
            return State;
        }
        const int32 FirstUndone = TopIndex(*Trans) + 1;
        TArray<int32> Applied;
        for (const FGuid& Id : TSet<FGuid>(Ids))
        {
            const int32 Index = Id.IsValid() ? Trans->FindTransactionIndex(Id) : INDEX_NONE;
            if (Index == INDEX_NONE)
            {
                ++State.Missing;
            }
            else if (Index >= FirstUndone)
            {
                ++State.Undone;
            }
            else
            {
                Applied.Add(Index);
            }
        }
        // Distinct indices: on top when they fill the last Applied.Num() undoable slots exactly, none below a barrier
        // (an editor mode can forbid undoing past the point where it started).
        Applied.Sort();
        State.Applied = Applied.Num();
        const int32 Barrier = Trans->GetCurrentUndoBarrier();
        State.bOnTop = State.Applied > 0 && Applied[0] == FirstUndone - State.Applied && Applied.Last() == FirstUndone - 1
            && (Barrier == INDEX_NONE || Applied[0] >= Barrier);
        return State;
    }

    int32 UndoAll(const TArray<FGuid>& Ids, FString& OutMessage)
    {
        const FTaskState State = Inspect(Ids);
        if (State.Missing > 0)
        {
            OutMessage = TEXT("Une partie des modifications de cette tâche n'est plus dans l'historique d'annulation (un niveau a été ouvert, ou elles ont été défaites puis remplacées par une autre modification) : rien n'a été défait.");
            return 0;
        }
        if (State.Applied == 0)
        {
            OutMessage = TEXT("Rien à défaire : les modifications de cette tâche sont déjà défaites (Ctrl+Y les refait une à une).");
            return 0;
        }
        if (!State.bOnTop)
        {
            OutMessage = TEXT("D'autres modifications ont été faites pendant ou après cette tâche : rien n'a été défait. Défais-les d'abord (Ctrl+Z), ou défais la tâche une modification à la fois.");
            return 0;
        }
        int32 Done = 0;
        while (Done < State.Applied && GEditor->UndoTransaction())
        {
            ++Done;
        }
        if (Done < State.Applied)
        {
            // All or nothing: what was undone is redone.
            for (int32 Index = 0; Index < Done; ++Index)
            {
                GEditor->RedoTransaction();
            }
            OutMessage = TEXT("L'éditeur a refusé d'annuler une partie de la tâche (Play In Editor ou mode d'édition en cours ?) : rien n'a été défait.");
            return 0;
        }
        OutMessage = FString::Printf(TEXT("%d modification(s) de la tâche défaite(s). Ctrl+Y les refait une à une."), Done);
        return Done;
    }
}
