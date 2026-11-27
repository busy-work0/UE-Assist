#include "Core/UEAssistDiff.h"

#include "Algo/Compare.h"

namespace UEAssist::Diff
{
    TArray<FString> SplitLines(const FString& Text)
    {
        TArray<FString> Lines;
        if (Text.IsEmpty())
        {
            return Lines;
        }
        Text.ParseIntoArray(Lines, TEXT("\n"), false);
        for (FString& Line : Lines)
        {
            Line.RemoveFromEnd(TEXT("\r"));
        }
        if (Text.EndsWith(TEXT("\n")) && Lines.Num() > 0 && Lines.Last().IsEmpty())
        {
            Lines.Pop();
        }
        return Lines;
    }

    namespace
    {
        enum class EOp : uint8 { Equal, Remove, Add };

        // FString == ignores case; source code does not.
        bool SameLine(const FString& X, const FString& Y)
        {
            return X.Equals(Y, ESearchCase::CaseSensitive);
        }

        struct FEdit
        {
            EOp Op;
            int32 OldIndex;
            int32 NewIndex;
        };
    }

    FString Unified(const FString& OldText, const FString& NewText, const FString& Path, FStats* OutStats, int32 Context)
    {
        const TArray<FString> A = SplitLines(OldText);
        const TArray<FString> B = SplitLines(NewText);
        FStats Stats;
        if (A.Num() == B.Num() && Algo::Compare(A, B, &SameLine))
        {
            if (OutStats) { *OutStats = Stats; }
            return FString();
        }

        const int64 Cells = static_cast<int64>(A.Num() + 1) * static_cast<int64>(B.Num() + 1);
        if (Cells > 9000000)
        {
            Stats.Removed = A.Num();
            Stats.Added = B.Num();
            if (OutStats) { *OutStats = Stats; }
            return FString::Printf(TEXT("--- a/%s\n+++ b/%s\n(fichier trop grand pour un diff ligne à ligne : %d lignes remplacées par %d)\n"), *Path, *Path, A.Num(), B.Num());
        }

        // Longest common subsequence table, filled from the end so the walk below goes forward.
        const int32 N = A.Num();
        const int32 M = B.Num();
        TArray<int32> Table;
        Table.SetNumZeroed((N + 1) * (M + 1));
        auto At = [&Table, M](int32 I, int32 J) -> int32& { return Table[I * (M + 1) + J]; };
        for (int32 I = N - 1; I >= 0; --I)
        {
            for (int32 J = M - 1; J >= 0; --J)
            {
                At(I, J) = SameLine(A[I], B[J]) ? At(I + 1, J + 1) + 1 : FMath::Max(At(I + 1, J), At(I, J + 1));
            }
        }

        TArray<FEdit> Edits;
        int32 I = 0;
        int32 J = 0;
        while (I < N || J < M)
        {
            if (I < N && J < M && SameLine(A[I], B[J]))
            {
                Edits.Add({ EOp::Equal, I++, J++ });
            }
            else if (J < M && (I >= N || At(I, J + 1) >= At(I + 1, J)))
            {
                Edits.Add({ EOp::Add, I, J++ });
                ++Stats.Added;
            }
            else
            {
                Edits.Add({ EOp::Remove, I++, J });
                ++Stats.Removed;
            }
        }

        FString Out = FString::Printf(TEXT("--- a/%s\n+++ b/%s\n"), *Path, *Path);
        int32 Index = 0;
        while (Index < Edits.Num())
        {
            if (Edits[Index].Op == EOp::Equal)
            {
                ++Index;
                continue;
            }
            // Extend the hunk while changes are separated by at most 2 * Context equal lines.
            const int32 Start = FMath::Max(0, Index - Context);
            int32 End = Index;
            int32 LastChange = Index;
            while (End < Edits.Num())
            {
                if (Edits[End].Op != EOp::Equal)
                {
                    LastChange = End;
                }
                else if (End - LastChange > 2 * Context)
                {
                    break;
                }
                ++End;
            }
            End = FMath::Min(Edits.Num(), LastChange + Context + 1);

            int32 OldCount = 0;
            int32 NewCount = 0;
            FString Body;
            for (int32 K = Start; K < End; ++K)
            {
                const FEdit& Edit = Edits[K];
                if (Edit.Op == EOp::Equal)
                {
                    Body += TEXT(" ") + A[Edit.OldIndex] + TEXT("\n");
                    ++OldCount;
                    ++NewCount;
                }
                else if (Edit.Op == EOp::Remove)
                {
                    Body += TEXT("-") + A[Edit.OldIndex] + TEXT("\n");
                    ++OldCount;
                }
                else
                {
                    Body += TEXT("+") + B[Edit.NewIndex] + TEXT("\n");
                    ++NewCount;
                }
            }
            const int32 OldStart = Edits[Start].OldIndex + (OldCount > 0 ? 1 : 0);
            const int32 NewStart = Edits[Start].NewIndex + (NewCount > 0 ? 1 : 0);
            Out += FString::Printf(TEXT("@@ -%d,%d +%d,%d @@\n"), OldStart, OldCount, NewStart, NewCount) + Body;
            Index = End;
        }

        if (OutStats) { *OutStats = Stats; }
        return Out;
    }
}
