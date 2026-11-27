#pragma once

#include "CoreMinimal.h"

enum class EUEAssistGpuClient : uint8
{
    None,
    LocalLLM,
    LocalImage
};

/**
 * One heavy local GPU workload at a time (the local LLM), plus the Play In Editor pause.
 * Game thread only.
 */
class UEASSISTEDITOR_API FUEAssistResourceGovernor
{
public:
    bool TryAcquire(EUEAssistGpuClient Client, FString& OutReason);
    void Release(EUEAssistGpuClient Client);

    EUEAssistGpuClient GetOwner() const { return Owner; }
    bool IsPlayInEditorActive() const { return bPlayInEditorActive; }
    void SetPlayInEditorActive(bool bActive) { bPlayInEditorActive = bActive; }

    static FString Describe(EUEAssistGpuClient Client);

private:
    EUEAssistGpuClient Owner = EUEAssistGpuClient::None;
    int32 RefCount = 0;
    bool bPlayInEditorActive = false;
};
