#pragma once

#include "CoreMinimal.h"

class UTransBuffer;

/**
 * Undo of a whole task. The editor's transaction buffer (Ctrl+Z) gives each transaction a unique id: the plugin notes the
 * ids a task created and later undoes them in one go, only while they are the most recent undoable changes. Otherwise
 * it does nothing: a later change of the user would be undone with them, or the task only in part.
 */
namespace UEAssist::Undo
{
    /**
     * Records the transactions finalized while it is alive (game thread): exactly the ones an action created. An undo
     * or redo during the action (Ctrl+Z, a console command) creates none, so it never adds the user's own changes.
     */
    class UEASSISTEDITOR_API FRecorder : public FNoncopyable
    {
    public:
        FRecorder();
        ~FRecorder();

        // Recorded transactions still in the buffer, oldest first, each once.
        TArray<FGuid> Finish();

    private:
        TWeakObjectPtr<UTransBuffer> Buffer;
        FDelegateHandle Handle;
        TArray<FGuid> Ids;
    };

    struct FTaskState
    {
        // Transactions of the task still applied (undoable) and already undone (redoable).
        int32 Applied = 0;
        int32 Undone = 0;
        // No longer in the buffer: opening a level clears it, an undo followed by another change discards the undone
        // ones, a full buffer drops the oldest.
        int32 Missing = 0;
        // The applied ones are exactly the topmost undoable transactions, above any undo barrier.
        bool bOnTop = false;

        bool CanUndoAll() const { return Applied > 0 && Missing == 0 && bOnTop; }
    };
    UEASSISTEDITOR_API FTaskState Inspect(const TArray<FGuid>& Ids);

    // Undoes every applied transaction of Ids when CanUndoAll; nothing otherwise (a failure part way is redone).
    // Returns how many were undone; OutMessage says what happened or why nothing did.
    UEASSISTEDITOR_API int32 UndoAll(const TArray<FGuid>& Ids, FString& OutMessage);
}
