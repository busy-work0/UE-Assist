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
    // Chat template present, and whether it has a reasoning ("thinking") section.
    bool bChatTemplate = false;
    bool bThinking = false;
    // Distinct roots of the tensor names ("blk", "model.diffusion_model", "first_stage_model", "v.blk"...), at most 32:
    // they tell what the file contains, whatever its name.
    TArray<FString> TensorRoots;
    int64 RepeatingLayerBytes = 0;
    int64 NonRepeatingBytes = 0;
    // Tokenizer facts llama.cpp compares before using a draft model (speculative decoding): tokenizer.ggml.model,
    // number of tokens, BOS/EOS ids and their add flags (-1 when the file does not say).
    FString TokenizerModel;
    int32 VocabSize = 0;
    int32 BosTokenId = -1;
    int32 EosTokenId = -1;
    int32 AddBos = -1;
    int32 AddEos = -1;
    // VocabPrefixHashes[k] = FNV-1a 64 of the token texts of ids [5, VocabSize - k), k = 0..min(128, VocabSize).
    // Two vocabularies whose sizes differ by up to 128 compare on their common part without keeping the token list.
    TArray<uint64> VocabPrefixHashes;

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
    // "model.diffusion_model.input_blocks.0.weight" -> "model.diffusion_model"; "blk.3.attn_q.weight" -> "blk";
    // "v.blk.0.attn" -> "v.blk". Two segments for the generic prefixes (model, v, cond_stage_model...), one otherwise.
    UEASSISTEDITOR_API FString TensorRoot(const FString& TensorName);
}
