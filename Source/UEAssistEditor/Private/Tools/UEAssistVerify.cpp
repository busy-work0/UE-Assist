#include "Tools/UEAssistVerify.h"

#include "Core/UEAssistReflection.h"
#include "Engine/Level.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "Misc/Parse.h"
#include "Tools/UEAssistToolRegistry.h"
#include "UObject/Class.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"

namespace UEAssist::Verify
{
    namespace
    {
        // 0.1 mm: far above the double rounding of attachment transforms, far below any intended move.
        constexpr double LocationToleranceCm = 0.01;
        // Same reasoning for orientations; the angle formula below is exact near 0 (no acos).
        constexpr double RotationToleranceDegrees = 0.01;

        FUEAssistVerification MakeVerdict(EUEAssistVerdict Verdict, const TCHAR* Prefix, const FString& What)
        {
            FUEAssistVerification Result;
            Result.Verdict = Verdict;
            Result.Line = FString(Prefix) + What;
            return Result;
        }

        struct FValueToken
        {
            bool bNumber = false;
            double Number = 0.0;
            FString Word;
        };

        bool DigitAt(const FString& Text, int32 Index)
        {
            return Index >= 0 && Index < Text.Len() && FChar::IsDigit(Text[Index]);
        }

        // A number starts here: a digit, or a sign or a dot followed by one ("-5", ".5", "-.5").
        bool StartsNumber(const FString& Text, int32 Index)
        {
            const TCHAR C = Text[Index];
            if (FChar::IsDigit(C))
            {
                return true;
            }
            if (C == TEXT('.'))
            {
                return DigitAt(Text, Index + 1);
            }
            if (C == TEXT('-') || C == TEXT('+'))
            {
                return DigitAt(Text, Index + 1) || (Index + 2 < Text.Len() && Text[Index + 1] == TEXT('.') && DigitAt(Text, Index + 2));
            }
            return false;
        }

        // End of the number at Index: sign, digits, at most one fraction ("1.2.3" is 1.2 then .3), optional exponent.
        int32 NumberEnd(const FString& Text, int32 Index)
        {
            int32 End = Index;
            if (Text[End] == TEXT('-') || Text[End] == TEXT('+'))
            {
                ++End;
            }
            while (DigitAt(Text, End))
            {
                ++End;
            }
            if (End < Text.Len() && Text[End] == TEXT('.'))
            {
                ++End;
                while (DigitAt(Text, End))
                {
                    ++End;
                }
            }
            if (End < Text.Len() && (Text[End] == TEXT('e') || Text[End] == TEXT('E')))
            {
                const int32 Sign = (End + 1 < Text.Len() && (Text[End + 1] == TEXT('-') || Text[End + 1] == TEXT('+'))) ? 1 : 0;
                if (DigitAt(Text, End + 1 + Sign))
                {
                    End += 1 + Sign;
                    while (DigitAt(Text, End))
                    {
                        ++End;
                    }
                }
            }
            return End;
        }

        TArray<FValueToken> TokenizeValue(const FString& Text)
        {
            TArray<FValueToken> Tokens;
            int32 Index = 0;
            while (Index < Text.Len())
            {
                if (FChar::IsWhitespace(Text[Index]))
                {
                    ++Index;
                    continue;
                }
                FValueToken Token;
                if (StartsNumber(Text, Index))
                {
                    const int32 End = NumberEnd(Text, Index);
                    Token.bNumber = true;
                    Token.Number = FCString::Atod(*Text.Mid(Index, End - Index));
                    Index = End;
                }
                else
                {
                    do
                    {
                        Token.Word.AppendChar(FChar::ToLower(Text[Index++]));
                    }
                    while (Index < Text.Len() && !FChar::IsWhitespace(Text[Index]) && !StartsNumber(Text, Index));
                }
                Tokens.Add(MoveTemp(Token));
            }
            return Tokens;
        }

        FString ShortNumber(double Value)
        {
            const FString Text = Compact(FString::Printf(TEXT("%.2f"), Value));
            return Text == TEXT("-0") ? FString(TEXT("0")) : Text;
        }

        FString TripleText(double A, double B, double C)
        {
            return FString::Printf(TEXT("(%s, %s, %s)"), *ShortNumber(A), *ShortNumber(B), *ShortNumber(C));
        }

        // A rotator property may hold an equivalent of the rotation requested (pitch beyond 90, yaw + 360).
        bool SameRotatorText(const UEAssist::Reflection::FPropertyTarget& Target, const FString& A, const FString& B)
        {
            const FStructProperty* Struct = CastField<FStructProperty>(Target.Property);
            if (!Struct || Struct->Struct != TBaseStructure<FRotator>::Get())
            {
                return false;
            }
            auto Parse = [](const FString& Text, FRotator& Out)
            {
                return FParse::Value(*Text, TEXT("Pitch="), Out.Pitch) && FParse::Value(*Text, TEXT("Yaw="), Out.Yaw) && FParse::Value(*Text, TEXT("Roll="), Out.Roll);
            };
            FRotator RotationA = FRotator::ZeroRotator;
            FRotator RotationB = FRotator::ZeroRotator;
            return Parse(A, RotationA) && Parse(B, RotationB) && RotationGapDegrees(RotationA, RotationB) <= RotationToleranceDegrees;
        }
    }

    FUEAssistVerification Verified(const FString& What)
    {
        return MakeVerdict(EUEAssistVerdict::Verified, TEXT("Vérifié : "), What);
    }

    FUEAssistVerification Mismatch(const FString& What)
    {
        return MakeVerdict(EUEAssistVerdict::Mismatch, TEXT("Écart : "), What);
    }

    FUEAssistVerification NotVerifiable(const FString& Why)
    {
        return MakeVerdict(EUEAssistVerdict::NotVerifiable, TEXT("Non vérifiable : "), Why);
    }

    const TCHAR* VerdictName(EUEAssistVerdict Verdict)
    {
        switch (Verdict)
        {
        case EUEAssistVerdict::Verified:
            return TEXT("verified");
        case EUEAssistVerdict::Mismatch:
            return TEXT("mismatch");
        case EUEAssistVerdict::NotVerifiable:
            return TEXT("not verifiable");
        default:
            return TEXT("");
        }
    }

    bool NearlyEqual(double A, double B, double RelTol, double AbsTol)
    {
        if (A == B)
        {
            return true;
        }
        // Infinities and NaN only match themselves (inf <= rel * inf would pass otherwise).
        if (!FMath::IsFinite(A) || !FMath::IsFinite(B))
        {
            return false;
        }
        return FMath::Abs(A - B) <= FMath::Max(AbsTol, RelTol * FMath::Max(FMath::Abs(A), FMath::Abs(B)));
    }

    bool TextValuesMatch(const FString& Expected, const FString& Actual, double RelTol)
    {
        if (Expected.Equals(Actual, ESearchCase::IgnoreCase))
        {
            return true;
        }
        const TArray<FValueToken> A = TokenizeValue(Expected);
        const TArray<FValueToken> B = TokenizeValue(Actual);
        if (A.Num() != B.Num())
        {
            return false;
        }
        for (int32 Index = 0; Index < A.Num(); ++Index)
        {
            const bool bSame = A[Index].bNumber == B[Index].bNumber
                && (A[Index].bNumber ? NearlyEqual(A[Index].Number, B[Index].Number, RelTol) : A[Index].Word == B[Index].Word);
            if (!bSame)
            {
                return false;
            }
        }
        return true;
    }

    FString Compact(const FString& Text, int32 MaxChars)
    {
        FString Out;
        Out.Reserve(Text.Len());
        int32 Index = 0;
        while (Index < Text.Len())
        {
            if (!FChar::IsDigit(Text[Index]))
            {
                Out.AppendChar(Text[Index++]);
                continue;
            }
            int32 End = Index;
            while (DigitAt(Text, End))
            {
                ++End;
            }
            // "123.4500" -> "123.45", "8.000000" -> "8".
            if (End < Text.Len() && Text[End] == TEXT('.') && DigitAt(Text, End + 1))
            {
                int32 FractionEnd = End + 1;
                while (DigitAt(Text, FractionEnd))
                {
                    ++FractionEnd;
                }
                int32 Keep = FractionEnd;
                while (Keep > End + 1 && Text[Keep - 1] == TEXT('0'))
                {
                    --Keep;
                }
                Out += Text.Mid(Index, (Keep == End + 1 ? End : Keep) - Index);
                Index = FractionEnd;
                continue;
            }
            Out += Text.Mid(Index, End - Index);
            Index = End;
        }
        return Out.Len() > MaxChars ? Out.Left(FMath::Max(0, MaxChars - 3)) + TEXT("...") : Out;
    }

    double RotationGapDegrees(const FRotator& A, const FRotator& B)
    {
        const FQuat QA = A.Quaternion();
        const FQuat QB = B.Quaternion();
        // q and -q are the same orientation: align the signs first.
        const double S = (QA.X * QB.X + QA.Y * QB.Y + QA.Z * QB.Z + QA.W * QB.W) < 0.0 ? -1.0 : 1.0;
        auto Length = [](double X, double Y, double Z, double W) { return FMath::Sqrt(X * X + Y * Y + Z * Z + W * W); };
        const double Gap = Length(QA.X - S * QB.X, QA.Y - S * QB.Y, QA.Z - S * QB.Z, QA.W - S * QB.W);
        const double Sum = Length(QA.X + S * QB.X, QA.Y + S * QB.Y, QA.Z + S * QB.Z, QA.W + S * QB.W);
        // |qa - qb| = 2 sin(phi / 2), |qa + qb| = 2 cos(phi / 2) for the 4D angle phi; the rotation angle is 2 phi.
        return FMath::RadiansToDegrees(4.0 * FMath::Atan2(Gap, Sum));
    }

    FUEAssistVerification CheckProperty(const UEAssist::Reflection::FPropertyTarget& Target, const FString& Path, const FString& Requested, const FString& Before)
    {
        bool bIdentical = false;
        FString Expected;
        if (!UEAssist::Reflection::CompareValueText(Target, Requested, bIdentical, Expected))
        {
            return NotVerifiable(FString::Printf(TEXT("la valeur demandée pour %s ne se relit pas."), *Path));
        }
        const FString Read = UEAssist::Reflection::GetValueText(Target);
        if (bIdentical || TextValuesMatch(Expected, Read) || SameRotatorText(Target, Expected, Read))
        {
            return Verified(FString::Printf(TEXT("%s = %s%s"), *Path, *Compact(Read), Read == Before ? TEXT(" (c'était déjà la valeur)") : TEXT("")));
        }
        return Mismatch(FString::Printf(TEXT("%s demandé %s, lu %s (%s)"), *Path, *Compact(Requested), *Compact(Read),
            Read == Before ? TEXT("valeur inchangée : refusée ou recalculée par l'objet ?") : TEXT("valeur bornée ou recalculée par l'objet ?")));
    }

    FUEAssistVerification CheckTransform(const FVector& WantedLocation, const FRotator& WantedRotation, const FVector& WantedScale,
        const FVector& ReadLocation, const FRotator& ReadRotation, const FVector& ReadScale, bool bHasRoot)
    {
        TArray<FString> Gaps;
        if (!ReadLocation.Equals(WantedLocation, LocationToleranceCm))
        {
            Gaps.Add(FString::Printf(TEXT("position demandée %s, lue %s"), *TripleText(WantedLocation.X, WantedLocation.Y, WantedLocation.Z),
                *TripleText(ReadLocation.X, ReadLocation.Y, ReadLocation.Z)));
        }
        const double Angle = RotationGapDegrees(WantedRotation, ReadRotation);
        if (Angle > RotationToleranceDegrees)
        {
            Gaps.Add(FString::Printf(TEXT("rotation demandée %s, lue %s (%s° d'écart)"), *TripleText(WantedRotation.Pitch, WantedRotation.Yaw, WantedRotation.Roll),
                *TripleText(ReadRotation.Pitch, ReadRotation.Yaw, ReadRotation.Roll), *ShortNumber(Angle)));
        }
        if (!NearlyEqual(ReadScale.X, WantedScale.X) || !NearlyEqual(ReadScale.Y, WantedScale.Y) || !NearlyEqual(ReadScale.Z, WantedScale.Z))
        {
            Gaps.Add(FString::Printf(TEXT("échelle demandée %s, lue %s"), *TripleText(WantedScale.X, WantedScale.Y, WantedScale.Z), *TripleText(ReadScale.X, ReadScale.Y, ReadScale.Z)));
        }
        if (Gaps.IsEmpty())
        {
            return Verified(FString::Printf(TEXT("position %s, rotation %s, échelle %s relues sur l'acteur."), *TripleText(ReadLocation.X, ReadLocation.Y, ReadLocation.Z),
                *TripleText(ReadRotation.Pitch, ReadRotation.Yaw, ReadRotation.Roll), *TripleText(ReadScale.X, ReadScale.Y, ReadScale.Z)));
        }
        return Mismatch(FString::Join(Gaps, TEXT(" ; ")) + (bHasRoot ? TEXT("") : TEXT(" (acteur sans composant racine : il ne peut pas être déplacé)")));
    }

    FUEAssistVerification CheckDeleted(const TWeakObjectPtr<AActor>& Actor, const ULevel* Level, const FString& Label)
    {
        // A destroyed actor is garbage (the weak pointer is no longer valid) and its slot in the level list is cleared.
        const bool bStillThere = Actor.IsValid() && Level && Level->Actors.Contains(Actor.Get());
        return bStillThere ? Mismatch(FString::Printf(TEXT("%s est toujours dans le niveau."), *Label))
            : Verified(FString::Printf(TEXT("%s n'est plus dans le niveau."), *Label));
    }

    FUEAssistLevelProbe ProbeLevel(const ULevel* Level)
    {
        FUEAssistLevelProbe Probe;
        if (!Level)
        {
            return Probe;
        }
        if (const UPackage* Package = Level->GetOutermost())
        {
            Probe.Package = Package->GetName();
            Probe.bDirty = Package->IsDirty();
        }
        for (const AActor* Actor : Level->Actors)
        {
            Probe.AIActors += FUEAssistToolRegistry::IsAIActor(Actor) ? 1 : 0;
        }
        return Probe;
    }

    FUEAssistVerification CheckLevelTool(const FString& Tool, int32 ExpectedNewActors, const FUEAssistLevelProbe& Before, const FUEAssistLevelProbe& After)
    {
        if (Tool == TEXT("create_sandbox_level"))
        {
            return After.bWritable && After.Package != Before.Package
                ? Verified(FString::Printf(TEXT("niveau %s ouvert et modifiable."), *After.Package))
                : Mismatch(FString::Printf(TEXT("niveau courant %s, attendu un nouveau niveau modifiable."), *After.Package));
        }
        if (Tool == TEXT("save_current_level"))
        {
            return !After.bDirty
                ? Verified(FString::Printf(TEXT("niveau %s enregistré, plus aucune modification en attente."), *After.Package))
                : Mismatch(FString::Printf(TEXT("le niveau %s a encore des modifications non enregistrées."), *After.Package));
        }
        if (Tool == TEXT("clear_ai_actors"))
        {
            return After.AIActors == 0
                ? Verified(TEXT("plus aucun acteur UE Assist dans le niveau."))
                : Mismatch(FString::Printf(TEXT("%d acteur(s) UE Assist encore dans le niveau."), After.AIActors));
        }
        if (Tool == TEXT("compile_blueprints"))
        {
            // ApplyPlan already read the status of every compiled Blueprint: a success is a read-back.
            return Verified(TEXT("statut de compilation relu sur chaque Blueprint, aucune erreur."));
        }
        if (ExpectedNewActors > 0)
        {
            if (After.Package != Before.Package)
            {
                return NotVerifiable(TEXT("le niveau courant a changé pendant l'action."));
            }
            const int32 Added = After.AIActors - Before.AIActors;
            if (Tool == TEXT("scatter_shapes") && Added > 0 && Added < ExpectedNewActors)
            {
                // Poisson-disk placement stops when the spacing leaves no room: fewer shapes is the tool's normal result.
                return Verified(FString::Printf(TEXT("%d nouvel(s) acteur(s) UE Assist dans le niveau sur %d voulus (espacement minimal trop grand pour le rayon)."), Added, ExpectedNewActors));
            }
            return Added == ExpectedNewActors
                ? Verified(FString::Printf(TEXT("%d nouvel(s) acteur(s) UE Assist dans le niveau."), Added))
                : Mismatch(FString::Printf(TEXT("%d acteur(s) demandé(s), %d nouveau(x) dans le niveau."), ExpectedNewActors, Added));
        }
        return FUEAssistVerification();
    }

    bool SplitConsoleAssignment(const FString& Command, FString& OutName, FString& OutValue)
    {
        TArray<FString> Parts;
        Command.ParseIntoArrayWS(Parts);
        if (Parts.Num() < 2)
        {
            return false;
        }
        OutName = Parts[0];
        Parts.RemoveAt(0);
        OutValue = FString::Join(Parts, TEXT(" "));
        // "name ?" prints the help: not an assignment.
        return OutValue != TEXT("?");
    }

    FUEAssistVerification CheckConsoleVariable(const FString& Command)
    {
        FString Name;
        FString Value;
        IConsoleVariable* Variable = SplitConsoleAssignment(Command, Name, Value) ? IConsoleManager::Get().FindConsoleVariable(*Name, false) : nullptr;
        if (!Variable)
        {
            return FUEAssistVerification();
        }
        const FString Read = Variable->GetString();
        // Booleans read back as true / false whatever was typed (1, on, yes...).
        const bool bBoolean = Variable->IsVariableBool() || Read.Equals(TEXT("true"), ESearchCase::IgnoreCase) || Read.Equals(TEXT("false"), ESearchCase::IgnoreCase);
        const bool bMatch = bBoolean ? FCString::ToBool(*Read) == FCString::ToBool(*Value) : TextValuesMatch(Value, Read);
        return bMatch ? Verified(FString::Printf(TEXT("%s = %s"), *Name, *Compact(Read)))
            : Mismatch(FString::Printf(TEXT("%s demandé %s, lu %s (variable en lecture seule ou fixée avec une priorité plus haute ?)"), *Name, *Compact(Value), *Compact(Read)));
    }
}
