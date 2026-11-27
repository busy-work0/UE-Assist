#pragma once

#include "CoreMinimal.h"

class AActor;
class FProperty;
class UWorld;

/**
 * Editable properties of objects, read and written with Unreal's own text format (the one of the Details panel and of
 * copy / paste): "1500", "True", "(X=0,Y=0,Z=100)", "(Pitch=0,Yaw=90,Roll=0)", "(R=1,G=0.5,B=0,A=1)", "Movable",
 * "/Game/Props/SM_Rock.SM_Rock". Only properties editable on an instance in the editor can be changed.
 */
namespace UEAssist::Reflection
{
    struct FPropertyTarget
    {
        UObject* Object = nullptr;
        FProperty* Property = nullptr;
    };

    // Actor of the editor world by label (as shown in the Outliner) or object name, case-insensitive.
    UEASSISTEDITOR_API AActor* FindActor(UWorld* World, const FString& NameOrLabel);
    // "Intensity" on the actor, or "<Component>.<Property>" on one of its components ("LightComponent0.Intensity",
    // "StaticMeshComponent.StaticMesh"); "Root." means the root component.
    UEASSISTEDITOR_API bool ResolveActorProperty(AActor* Actor, const FString& Path, FPropertyTarget& Out, FString& OutError);
    UEASSISTEDITOR_API bool ResolveProperty(UObject* Object, const FString& Name, FPropertyTarget& Out, FString& OutError);

    UEASSISTEDITOR_API bool IsEditable(const FProperty* Property);
    UEASSISTEDITOR_API FString GetValueText(const FPropertyTarget& Target);
    // Imports the text into the property with the editor change notifications (PreEditChange / PostEditChangeProperty).
    // The caller opens the undo transaction. Fails without changing anything when the text does not parse.
    UEASSISTEDITOR_API bool SetValueText(const FPropertyTarget& Target, const FString& Text, FString& OutError);
    // Parses Text exactly as SetValueText does (onto a copy of the current value, so a partial struct text only sets its
    // fields) without changing the object. bOutIdentical: the current value already equals it (FProperty::Identical);
    // OutExpected: the parsed value in the format of GetValueText. False when the text does not parse.
    UEASSISTEDITOR_API bool CompareValueText(const FPropertyTarget& Target, const FString& Text, bool& bOutIdentical, FString& OutExpected);

    // "Name (Type) = Value" for the editable properties of an object, at most MaxProperties, long values cut.
    UEASSISTEDITOR_API TArray<FString> DescribeProperties(const UObject* Object, int32 MaxProperties, const FString& Filter = FString());
}
