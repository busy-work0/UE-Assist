#pragma once

#include "CoreMinimal.h"

/** Model facts read from a GGUF header, used to size GPU offload and context. */
struct UEASSISTEDITOR_API FUEAssistGgufInfo
{
    bool bValid = false;
    FString Error;
    FString Architecture;
    FString Name;
    // general.size_label, e.g. "9B" or "8x7B" (empty in older files).
    FString SizeLabel;
    int32 BlockCount = 0;
    int32 ContextLength = 0;
    int32 EmbeddingLength = 0;
    int32 HeadCount = 0;
    int32 HeadCountKv = 0;
    int32 KeyLength = 0;
    int32 ValueLength = 0;
    int32 ExpertCount = 0;
    // Experts active per token (MoE): only their weights are read for each token.
    int32 ExpertUsedCount = 0;
    int64 FileSize = 0;
    int64 RepeatingLayerBytes = 0;
    int64 NonRepeatingBytes = 0;

    int64 AverageLayerBytes() const
    {
        if (BlockCount <= 0)
        {
            return 0;
        }
        if (RepeatingLayerBytes > 0)
        {
            return RepeatingLayerBytes / BlockCount;
        }
        return FileSize / (BlockCount + 1);
    }
};

namespace UEAssist::Gguf
{
    UEASSISTEDITOR_API FUEAssistGgufInfo ReadInfo(const FString& Path);
    // Parses a header held in memory. TotalFileSize is the size of the whole file (tensor data included).
    UEASSISTEDITOR_API FUEAssistGgufInfo ParseHeader(const TArray<uint8>& Bytes, int64 TotalFileSize, bool& bOutNeedMoreData);
}
