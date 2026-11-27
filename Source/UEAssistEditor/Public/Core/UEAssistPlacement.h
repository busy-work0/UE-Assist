#pragma once

#include "CoreMinimal.h"

namespace UEAssist::Placement
{
    // Deterministic Poisson-disk sampling in a disc (dart throwing). Same seed, same points.
    // Returns fewer points than requested when MinSpacing makes the disc too crowded.
    UEASSISTEDITOR_API TArray<FVector2D> ScatterInDisc(int32 Count, double Radius, double MinSpacing, int32 Seed);

    // Regular grid centred on the origin.
    UEASSISTEDITOR_API TArray<FVector2D> Grid(int32 Rows, int32 Cols, double Spacing);
}
