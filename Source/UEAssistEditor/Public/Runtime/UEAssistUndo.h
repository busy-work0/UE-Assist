#pragma once

#include "CoreMinimal.h"

/**
 * Undo of a whole task. The editor's transaction buffer (Ctrl+Z) gives each transaction a unique id: the plugin notes the
 * ids a task created and later undoes them in one go, only while they are the most recent undoable changes. Otherwise
 * it does nothing: a later change of the user would be undone with them, or the task only in part.
 */
namespace UEAssist::Undo
{
    // Id of the transaction Ctrl+Z undoes next; invalid when there is none.
    UEASSISTEDITOR_API FGuid TopId();

    // Transactions recorded since Before was the next to undo, oldest first (at most 256).
    UEASSISTEDITOR_API TArray<FGuid> NewSince(const FGuid& Before);

    struct FTaskState
    {
        // Transactions of the task still applied (undoable) and already undone (redoable).
        int32 Applied = 0;
        int32 Undone = 0;
        // No longer in the buffer: discarded after an undo followed by another change, or dropped when the buffer is full.
        int32 Missing = 0;
        // The applied ones are exactly the topmost undoable transactions.
        bool bOnTop = false;
    };
    UEASSISTEDITOR_API FTaskState Inspect(const TArray<FGuid>& Ids);

    // Undoes every applied transaction of Ids when they are all on top and none is missing; nothing otherwise.
    // Returns how many were undone; OutMessage says what happened or why nothing did.
    UEASSISTEDITOR_API int32 UndoAll(const TArray<FGuid>& Ids, FString& OutMessage);
}
