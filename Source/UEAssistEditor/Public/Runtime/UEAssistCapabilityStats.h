#pragma once

#include "CoreMinimal.h"
#include "UEAssistTypes.h"

struct FUEAssistCapabilityEntry
{
    int32 Runs = 0;
    int32 FirstTry = 0;
    int32 Succeeded = 0;

    // Laplace-smoothed success rate: 0.5 without data, converges to the measured rate.
    double Score() const { return (Succeeded + 1.0) / (Runs + 2.0); }
};

/**
 * Measured capability profile: success of each provider per kind of work,
 * stored in Saved/UE_ASSIST/capabilities.json. Game thread only.
 */
class UEASSISTEDITOR_API FUEAssistCapabilityStats
{
public:
    static FUEAssistCapabilityStats& Get();
    static FString GetPath();

    void Load();
    void Save() const;
    void Record(const FString& ProviderId, EUEAssistWorkType WorkType, bool bSucceeded, bool bFirstTry);
    FUEAssistCapabilityEntry GetEntry(const FString& ProviderId, EUEAssistWorkType WorkType) const;

    // Local stays the default (free, private) until it has enough runs and online is clearly better.
    static EUEAssistEngine ChooseEngine(const FUEAssistCapabilityEntry& Local, const FUEAssistCapabilityEntry& Online);

    FString Describe() const;
    void ResetForTests() { Entries.Reset(); }

private:
    static FString Key(const FString& ProviderId, EUEAssistWorkType WorkType);
    TMap<FString, FUEAssistCapabilityEntry> Entries;
};
