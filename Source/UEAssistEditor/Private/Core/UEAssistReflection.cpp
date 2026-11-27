#include "Core/UEAssistReflection.h"

#include "Components/ActorComponent.h"
#include "Components/SceneComponent.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "Misc/OutputDeviceNull.h"
#include "UObject/UnrealType.h"

namespace UEAssist::Reflection
{
    namespace
    {
        constexpr int32 MaxValueChars = 300;

        class FErrorCapture : public FOutputDevice
        {
        public:
            FString Text;
            virtual void Serialize(const TCHAR* Message, ELogVerbosity::Type, const FName&) override
            {
                Text += Message;
            }
        };

        UActorComponent* FindComponent(AActor* Actor, const FString& Name)
        {
            if (Name.Equals(TEXT("Root"), ESearchCase::IgnoreCase) || Name.Equals(TEXT("RootComponent"), ESearchCase::IgnoreCase))
            {
                return Actor->GetRootComponent();
            }
            TArray<UActorComponent*> Components;
            Actor->GetComponents(Components);
            for (UActorComponent* Component : Components)
            {
                if (Component && Component->GetName().Equals(Name, ESearchCase::IgnoreCase))
                {
                    return Component;
                }
            }
            // A property of the actor that holds a component ("LightComponent", "StaticMeshComponent").
            if (const FObjectPropertyBase* Holder = CastField<FObjectPropertyBase>(Actor->GetClass()->FindPropertyByName(FName(*Name))))
            {
                return Cast<UActorComponent>(Holder->GetObjectPropertyValue_InContainer(Actor));
            }
            return nullptr;
        }

        // The one import of a text into a property value: SetValueText and CompareValueText must accept and read a
        // text the same way (End only checked for null, as before), or the read-back would disagree with the write.
        const TCHAR* ImportValue(const FPropertyTarget& Target, const FString& Text, void* Data, FOutputDevice& Errors)
        {
            return Target.Property->ImportText_Direct(*Text.TrimStartAndEnd(), Data, Target.Object, PPF_None, &Errors);
        }
    }

    AActor* FindActor(UWorld* World, const FString& NameOrLabel)
    {
        if (!World)
        {
            return nullptr;
        }
        const FString Wanted = NameOrLabel.TrimStartAndEnd();
        AActor* ByName = nullptr;
        for (TActorIterator<AActor> It(World); It; ++It)
        {
            AActor* Actor = *It;
            if (!IsValid(Actor))
            {
                continue;
            }
            if (Actor->GetActorLabel().Equals(Wanted, ESearchCase::IgnoreCase))
            {
                return Actor;
            }
            if (!ByName && Actor->GetName().Equals(Wanted, ESearchCase::IgnoreCase))
            {
                ByName = Actor;
            }
        }
        return ByName;
    }

    bool IsEditable(const FProperty* Property)
    {
        return Property && Property->HasAnyPropertyFlags(CPF_Edit)
            && !Property->HasAnyPropertyFlags(CPF_EditConst | CPF_DisableEditOnInstance | CPF_Deprecated);
    }

    bool ResolveProperty(UObject* Object, const FString& Name, FPropertyTarget& Out, FString& OutError)
    {
        Out = FPropertyTarget();
        if (!Object)
        {
            OutError = TEXT("Objet introuvable.");
            return false;
        }
        FProperty* Property = Object->GetClass()->FindPropertyByName(FName(*Name));
        if (!Property)
        {
            // Display names and case differ from the C++ names more often than not.
            for (TFieldIterator<FProperty> It(Object->GetClass()); It; ++It)
            {
                if (It->GetName().Equals(Name, ESearchCase::IgnoreCase) || It->GetDisplayNameText().ToString().Replace(TEXT(" "), TEXT("")).Equals(Name.Replace(TEXT(" "), TEXT("")), ESearchCase::IgnoreCase))
                {
                    Property = *It;
                    break;
                }
            }
        }
        if (!Property)
        {
            OutError = FString::Printf(TEXT("Propriété « %s » introuvable sur %s (%s)."), *Name, *Object->GetName(), *Object->GetClass()->GetName());
            return false;
        }
        if (!IsEditable(Property))
        {
            OutError = FString::Printf(TEXT("Propriété « %s » non modifiable dans l'éditeur (lecture seule ou réservée)."), *Property->GetName());
            return false;
        }
        Out.Object = Object;
        Out.Property = Property;
        return true;
    }

    bool ResolveActorProperty(AActor* Actor, const FString& Path, FPropertyTarget& Out, FString& OutError)
    {
        if (!Actor)
        {
            OutError = TEXT("Acteur introuvable.");
            return false;
        }
        FString ComponentName;
        FString PropertyName;
        if (!Path.Split(TEXT("."), &ComponentName, &PropertyName))
        {
            return ResolveProperty(Actor, Path.TrimStartAndEnd(), Out, OutError);
        }
        UActorComponent* Component = FindComponent(Actor, ComponentName.TrimStartAndEnd());
        if (!Component)
        {
            OutError = FString::Printf(TEXT("Composant « %s » introuvable sur %s."), *ComponentName, *Actor->GetActorLabel());
            return false;
        }
        return ResolveProperty(Component, PropertyName.TrimStartAndEnd(), Out, OutError);
    }

    FString GetValueText(const FPropertyTarget& Target)
    {
        if (!Target.Object || !Target.Property)
        {
            return FString();
        }
        FString Value;
        Target.Property->ExportText_InContainer(0, Value, Target.Object, Target.Object, Target.Object, PPF_None);
        return Value;
    }

    bool SetValueText(const FPropertyTarget& Target, const FString& Text, FString& OutError)
    {
        if (!Target.Object || !Target.Property)
        {
            OutError = TEXT("Cible invalide.");
            return false;
        }
        // Parse into a scratch copy first: a value that does not parse leaves the object untouched.
        FProperty* Property = Target.Property;
        void* Scratch = FMemory::Malloc(Property->GetSize(), Property->GetMinAlignment());
        Property->InitializeValue(Scratch);
        Property->CopyCompleteValue(Scratch, Property->ContainerPtrToValuePtr<void>(Target.Object));
        FErrorCapture Errors;
        const TCHAR* End = ImportValue(Target, Text, Scratch, Errors);
        if (!End)
        {
            Property->DestroyValue(Scratch);
            FMemory::Free(Scratch);
            OutError = FString::Printf(TEXT("Valeur « %s » invalide pour %s (%s). %s"), *Text.Left(200), *Property->GetName(), *Property->GetCPPType(), *Errors.Text.Left(200));
            return false;
        }

        Target.Object->Modify();
        Target.Object->PreEditChange(Property);
        Property->CopyCompleteValue(Property->ContainerPtrToValuePtr<void>(Target.Object), Scratch);
        FPropertyChangedEvent Event(Property, EPropertyChangeType::ValueSet);
        Target.Object->PostEditChangeProperty(Event);
        Property->DestroyValue(Scratch);
        FMemory::Free(Scratch);
        return true;
    }

    bool CompareValueText(const FPropertyTarget& Target, const FString& Text, bool& bOutIdentical, FString& OutExpected)
    {
        bOutIdentical = false;
        OutExpected.Reset();
        if (!Target.Object || !Target.Property)
        {
            return false;
        }
        // Same scratch as SetValueText: a copy of the current value, the object itself is never touched.
        FProperty* Property = Target.Property;
        const void* Current = Property->ContainerPtrToValuePtr<void>(Target.Object);
        void* Scratch = FMemory::Malloc(Property->GetSize(), Property->GetMinAlignment());
        Property->InitializeValue(Scratch);
        Property->CopyCompleteValue(Scratch, Current);
        FErrorCapture Errors;
        const bool bParsed = ImportValue(Target, Text, Scratch, Errors) != nullptr;
        if (bParsed)
        {
            bOutIdentical = Property->Identical(Current, Scratch, PPF_None);
            // Delta == Data: the whole value, in the format of GetValueText.
            Property->ExportText_Direct(OutExpected, Scratch, Scratch, Target.Object, PPF_None);
        }
        Property->DestroyValue(Scratch);
        FMemory::Free(Scratch);
        return bParsed;
    }

    TArray<FString> DescribeProperties(const UObject* Object, int32 MaxProperties, const FString& Filter)
    {
        TArray<FString> Lines;
        if (!Object)
        {
            return Lines;
        }
        for (TFieldIterator<FProperty> It(Object->GetClass()); It && Lines.Num() < MaxProperties; ++It)
        {
            FProperty* Property = *It;
            if (!IsEditable(Property) || (!Filter.IsEmpty() && !Property->GetName().Contains(Filter)))
            {
                continue;
            }
            FString Value;
            Property->ExportText_InContainer(0, Value, Object, Object, const_cast<UObject*>(Object), PPF_None);
            if (Value.Len() > MaxValueChars)
            {
                Value = Value.Left(MaxValueChars) + TEXT("...");
            }
            Lines.Add(FString::Printf(TEXT("%s (%s) = %s"), *Property->GetName(), *Property->GetCPPType(), *Value));
        }
        return Lines;
    }
}
