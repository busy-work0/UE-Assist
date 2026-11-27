#include "Core/UEAssistPlacement.h"

#include "Math/RandomStream.h"

namespace UEAssist::Placement
{
    TArray<FVector2D> ScatterInDisc(int32 Count, double Radius, double MinSpacing, int32 Seed)
    {
        TArray<FVector2D> Points;
        if (Count <= 0 || Radius <= 0.0)
        {
            return Points;
        }

        FRandomStream Stream(Seed);
        const double MinSpacingSq = MinSpacing * MinSpacing;
        const int32 MaxAttempts = Count * 30;
        for (int32 Attempt = 0; Attempt < MaxAttempts && Points.Num() < Count; ++Attempt)
        {
            const double Distance = Radius * FMath::Sqrt(static_cast<double>(Stream.GetFraction()));
            const double Angle = 2.0 * UE_DOUBLE_PI * static_cast<double>(Stream.GetFraction());
            const FVector2D Candidate(Distance * FMath::Cos(Angle), Distance * FMath::Sin(Angle));

            bool bFarEnough = true;
            for (const FVector2D& Existing : Points)
            {
                if (FVector2D::DistSquared(Existing, Candidate) < MinSpacingSq)
                {
                    bFarEnough = false;
                    break;
                }
            }
            if (bFarEnough)
            {
                Points.Add(Candidate);
            }
        }
        return Points;
    }

    TArray<FVector2D> Grid(int32 Rows, int32 Cols, double Spacing)
    {
        TArray<FVector2D> Points;
        if (Rows <= 0 || Cols <= 0)
        {
            return Points;
        }
        const double OffsetX = (Cols - 1) * Spacing * 0.5;
        const double OffsetY = (Rows - 1) * Spacing * 0.5;
        for (int32 Row = 0; Row < Rows; ++Row)
        {
            for (int32 Col = 0; Col < Cols; ++Col)
            {
                Points.Add(FVector2D(Col * Spacing - OffsetX, Row * Spacing - OffsetY));
            }
        }
        return Points;
    }
}
