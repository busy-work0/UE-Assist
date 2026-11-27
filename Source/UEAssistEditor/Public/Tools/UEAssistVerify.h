#pragma once

#include "CoreMinimal.h"

class AActor;
class ULevel;

namespace UEAssist::Reflection
{
    struct FPropertyTarget;
}

/** Outcome of the read-back that follows an agent write (same call, no model involved). */
enum class EUEAssistVerdict : uint8
{
    // Nothing to check: a read tool, or a call that failed, was refused or repeated (nothing was written).
    None,
    // The state read back matches the request.
    Verified,
    // The write ran but the state read back differs (clamped, recalculated by the object, partly applied).
    Mismatch,
    // The write ran and nothing typed can be read back (Python, most console commands, extension tools without Verify).
    NotVerifiable
};

/** Verdict of one write and the line that ends its observation ("Vérifié : ...", "Écart : ...", "Non vérifiable : ..."). */
struct FUEAssistVerification
{
    EUEAssistVerdict Verdict = EUEAssistVerdict::None;
    FString Line;
};

/** What the level tools change, read just before and just after one of them runs. */
struct FUEAssistLevelProbe
{
    // Package of the current level.
    FString Package;
    // Actors created by UE Assist (FUEAssistToolRegistry::IsAIActor).
    int32 AIActors = 0;
    bool bDirty = false;
    // Inside the allowed roots, editor not playing (FUEAssistToolRegistry::CheckLevelWriteAccess).
    bool bWritable = false;
};

/**
 * Post-conditions of the agent write tools, read back right after the write on the game thread. Read-only: nothing is
 * modified and the undo history is untouched. The comparisons tolerate what the engine does not keep exactly:
 *  - numbers: |a - b| <= max(abs, rel * max(|a|, |b|)) with rel = 1e-4: float storage (2^-24 ~ 6e-8 relative) and the
 *    6 decimals of Unreal's text export stay far below it, a clamp or a recalculated value far above;
 *  - rotations: the angle between the two orientations, 4 atan2(|qa - s qb|, |qa + s qb|) with s = sign(qa . qb):
 *    equivalent rotators (pitch beyond 90, yaw + 360) give 0, and the formula keeps full precision near 0;
 *  - Unreal text values: token by token, numbers with the rule above, words case-insensitively, spaces ignored.
 * A check never turns a write into a failure: the verdict informs the model and the statistics only.
 */
namespace UEAssist::Verify
{
    UEASSISTEDITOR_API FUEAssistVerification Verified(const FString& What);
    UEASSISTEDITOR_API FUEAssistVerification Mismatch(const FString& What);
    UEASSISTEDITOR_API FUEAssistVerification NotVerifiable(const FString& Why);
    // "verified", "mismatch", "not verifiable", or "" for None (logs, statistics).
    UEASSISTEDITOR_API const TCHAR* VerdictName(EUEAssistVerdict Verdict);

    UEASSISTEDITOR_API bool NearlyEqual(double A, double B, double RelTol = 1e-4, double AbsTol = 1e-6);
    UEASSISTEDITOR_API bool TextValuesMatch(const FString& Expected, const FString& Actual, double RelTol = 1e-4);
    // Text export shortened for the verdict line: "(X=5.000000,Y=0.500000)" -> "(X=5,Y=0.5)", at most MaxChars.
    UEASSISTEDITOR_API FString Compact(const FString& Text, int32 MaxChars = 160);
    // Angle in degrees between two orientations (0 for equivalent rotators).
    UEASSISTEDITOR_API double RotationGapDegrees(const FRotator& A, const FRotator& B);

    // set_property. Requested is parsed as SetValueText parses it and compared with the value read back from Target
    // (resolved again after the write); Before, the text before the write, tells "unchanged" from "changed to another".
    UEASSISTEDITOR_API FUEAssistVerification CheckProperty(const UEAssist::Reflection::FPropertyTarget& Target, const FString& Path, const FString& Requested, const FString& Before);
    // transform_actor: the requested pose against the pose read back from the actor.
    UEASSISTEDITOR_API FUEAssistVerification CheckTransform(const FVector& WantedLocation, const FRotator& WantedRotation, const FVector& WantedScale,
        const FVector& ReadLocation, const FRotator& ReadRotation, const FVector& ReadScale, bool bHasRoot);
    // delete_actor: the actor itself (weak pointer taken before the deletion; labels are not unique) has left Level.
    UEASSISTEDITOR_API FUEAssistVerification CheckDeleted(const TWeakObjectPtr<AActor>& Actor, const ULevel* Level, const FString& Label);

    // Level tools. bWritable is left false: the caller knows the project rules.
    UEASSISTEDITOR_API FUEAssistLevelProbe ProbeLevel(const ULevel* Level);
    // ExpectedNewActors: the tool's ActorCost for creation tools, 0 otherwise. None when the tool has no post-condition.
    UEASSISTEDITOR_API FUEAssistVerification CheckLevelTool(const FString& Tool, int32 ExpectedNewActors, const FUEAssistLevelProbe& Before, const FUEAssistLevelProbe& After);

    // console_command: "name value" (value not "?"), split on white space.
    UEASSISTEDITOR_API bool SplitConsoleAssignment(const FString& Command, FString& OutName, FString& OutValue);
    // A console variable assignment read back from the console manager; None for any other command.
    UEASSISTEDITOR_API FUEAssistVerification CheckConsoleVariable(const FString& Command);
}
