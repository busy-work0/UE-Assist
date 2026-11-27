#pragma once

#include "CoreMinimal.h"

/**
 * Server-Sent Events decoder working on raw bytes.
 * Lines are only decoded once complete, so a UTF-8 character split across two network reads is never corrupted.
 */
class UEASSISTEDITOR_API FUEAssistSseParser
{
public:
    using FOnEvent = TFunctionRef<void(const FString& /*EventName*/, const FString& /*Data*/)>;

    void Feed(const uint8* Bytes, int32 Num, FOnEvent OnEvent);
    void Flush(FOnEvent OnEvent);

private:
    void ProcessLine(const uint8* Line, int32 Len, FOnEvent OnEvent);
    void Dispatch(FOnEvent OnEvent);

    TArray<uint8> Pending;
    FString EventName;
    FString Data;
    bool bHasData = false;
};
