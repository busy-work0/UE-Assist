#pragma once

#include "CoreMinimal.h"
#include "UEAssistTypes.h"

/** Session budget for online providers: request cap and real usage/cost from the API usage fields. Game thread only. */
class UEASSISTEDITOR_API FUEAssistOnlineSession
{
public:
    static FUEAssistOnlineSession& Get();

    // Checks the project rule and the per-session request cap.
    bool CanStart(FString& OutReason) const;
    void RecordRequest() { ++Requests; }
    void RecordUsage(const FUEAssistUsage& Usage) { Total.Accumulate(Usage); }

    int32 GetRequests() const { return Requests; }
    const FUEAssistUsage& GetTotal() const { return Total; }
    FString Describe() const;

    static bool IsAllowedByProject();

private:
    int32 Requests = 0;
    FUEAssistUsage Total;
};
