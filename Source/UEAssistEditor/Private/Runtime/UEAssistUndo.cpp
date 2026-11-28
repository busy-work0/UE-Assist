#include "Runtime/UEAssistUndo.h"

#include "Algo/Reverse.h"
#include "Editor.h"
#include "Editor/Transactor.h"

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
    FGuid TopId()
    {
        const UTransactor* Trans = Transactor();
        const FTransaction* Top = Trans && TopIndex(*Trans) >= 0 ? Trans->GetTransaction(TopIndex(*Trans)) : nullptr;
        return Top ? Top->GetId() : FGuid();
    }

    TArray<FGuid> NewSince(const FGuid& Before)
    {
        // Walks down from the top until the transaction that was on top before. If the buffer dropped that one when it
        // got full, everything older went with it: what is left is new.
        TArray<FGuid> Ids;
        const UTransactor* Trans = Transactor();
        if (!Trans)
        {
            return Ids;
        }
        for (int32 Index = TopIndex(*Trans); Index >= 0 && Ids.Num() < 256; --Index)
        {
            const FTransaction* Transaction = Trans->GetTransaction(Index);
            if (!Transaction || Transaction->GetId() == Before)
            {
                break;
            }
            Ids.Add(Transaction->GetId());
        }
        Algo::Reverse(Ids);
        return Ids;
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
        for (const FGuid& Id : Ids)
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
        // Distinct indices: on top when they fill the last Applied.Num() undoable slots exactly.
        Applied.Sort();
        State.Applied = Applied.Num();
        State.bOnTop = State.Applied > 0 && Applied[0] == FirstUndone - State.Applied && Applied.Last() == FirstUndone - 1;
        return State;
    }

    int32 UndoAll(const TArray<FGuid>& Ids, FString& OutMessage)
    {
        const FTaskState State = Inspect(Ids);
        if (State.Missing > 0)
        {
            OutMessage = TEXT("Une partie des modifications de cette tâche n'est plus dans l'historique d'annulation (défaite puis remplacée par une autre modification, ou historique plein) : rien n'a été défait. Ctrl+Z reste possible, une modification à la fois.");
            return 0;
        }
        if (State.Applied == 0)
        {
            OutMessage = TEXT("Rien à défaire : les modifications de cette tâche sont déjà défaites (Ctrl+Y pour les refaire).");
            return 0;
        }
        if (!State.bOnTop)
        {
            OutMessage = TEXT("D'autres modifications ont été faites après cette tâche : rien n'a été défait. Défais-les d'abord (Ctrl+Z), ou défais la tâche une modification à la fois.");
            return 0;
        }
        int32 Done = 0;
        while (Done < State.Applied && GEditor->UndoTransaction())
        {
            ++Done;
        }
        OutMessage = Done == State.Applied
            ? FString::Printf(TEXT("%d modification(s) de la tâche défaite(s). Ctrl+Y pour refaire."), Done)
            : FString::Printf(TEXT("%d modification(s) sur %d défaite(s) : l'éditeur a refusé la suite (Play In Editor en cours ?)."), Done, State.Applied);
        return Done;
    }
}
