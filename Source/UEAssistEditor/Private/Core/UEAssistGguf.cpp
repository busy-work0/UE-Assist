#include "Core/UEAssistGguf.h"

#include "HAL/FileManager.h"
#include "Templates/UniquePtr.h"

namespace
{
    enum EGgufType : uint32
    {
        GGUF_UINT8 = 0,
        GGUF_INT8 = 1,
        GGUF_UINT16 = 2,
        GGUF_INT16 = 3,
        GGUF_UINT32 = 4,
        GGUF_INT32 = 5,
        GGUF_FLOAT32 = 6,
        GGUF_BOOL = 7,
        GGUF_STRING = 8,
        GGUF_ARRAY = 9,
        GGUF_UINT64 = 10,
        GGUF_INT64 = 11,
        GGUF_FLOAT64 = 12
    };

    // Bounds-checked reader: once a read runs past the buffer, every later read returns zero and bFailed stays set.
    class FCursor
    {
    public:
        explicit FCursor(const TArray<uint8>& InBytes) : Bytes(InBytes) {}

        template<typename T>
        T Read()
        {
            T Value{};
            if (Require(sizeof(T)))
            {
                FMemory::Memcpy(&Value, Bytes.GetData() + Offset, sizeof(T));
                Offset += sizeof(T);
            }
            return Value;
        }

        FString ReadString()
        {
            const uint64 Len = Read<uint64>();
            if (!Require(Len))
            {
                return FString();
            }
            const FUTF8ToTCHAR Converted(reinterpret_cast<const ANSICHAR*>(Bytes.GetData() + Offset), static_cast<int32>(Len));
            Offset += Len;
            return FString(Converted.Length(), Converted.Get());
        }

        void Skip(uint64 Num)
        {
            if (Require(Num))
            {
                Offset += Num;
            }
        }

        void SkipString()
        {
            Skip(Read<uint64>());
        }

        // The next Num bytes where they lie in the buffer (nullptr past the end), then skips them.
        const uint8* ReadBytes(uint64 Num)
        {
            if (!Require(Num))
            {
                return nullptr;
            }
            const uint8* Data = Bytes.GetData() + Offset;
            Offset += Num;
            return Data;
        }

        uint64 Tell() const { return Offset; }
        bool Failed() const { return bFailed; }
        // Malformed content (unknown type...): reading more of the file would not help.
        void Fail() { bFailed = true; bMalformed = true; }
        bool Malformed() const { return bMalformed; }

    private:
        bool Require(uint64 Num)
        {
            if (bFailed || Num > static_cast<uint64>(Bytes.Num()) || Offset + Num > static_cast<uint64>(Bytes.Num()))
            {
                bFailed = true;
                return false;
            }
            return true;
        }

        const TArray<uint8>& Bytes;
        uint64 Offset = 0;
        bool bFailed = false;
        bool bMalformed = false;
    };

    uint64 ScalarSize(uint32 Type)
    {
        switch (Type)
        {
        case GGUF_UINT8: case GGUF_INT8: case GGUF_BOOL: return 1;
        case GGUF_UINT16: case GGUF_INT16: return 2;
        case GGUF_UINT32: case GGUF_INT32: case GGUF_FLOAT32: return 4;
        case GGUF_UINT64: case GGUF_INT64: case GGUF_FLOAT64: return 8;
        default: return 0;
        }
    }

    bool ReadScalarAsInt(FCursor& Cursor, uint32 Type, int64& OutValue)
    {
        switch (Type)
        {
        case GGUF_UINT8: OutValue = Cursor.Read<uint8>(); return true;
        case GGUF_INT8: OutValue = Cursor.Read<int8>(); return true;
        case GGUF_UINT16: OutValue = Cursor.Read<uint16>(); return true;
        case GGUF_INT16: OutValue = Cursor.Read<int16>(); return true;
        case GGUF_UINT32: OutValue = Cursor.Read<uint32>(); return true;
        case GGUF_INT32: OutValue = Cursor.Read<int32>(); return true;
        case GGUF_UINT64: OutValue = static_cast<int64>(Cursor.Read<uint64>()); return true;
        case GGUF_INT64: OutValue = Cursor.Read<int64>(); return true;
        case GGUF_BOOL: OutValue = Cursor.Read<uint8>(); return true;
        case GGUF_FLOAT32: OutValue = static_cast<int64>(Cursor.Read<float>()); return true;
        case GGUF_FLOAT64: OutValue = static_cast<int64>(Cursor.Read<double>()); return true;
        default: Cursor.Fail(); return false;
        }
    }

    // Reads one value. Integer scalars (or the max of a small integer array) are returned through OutInt.
    bool ReadValue(FCursor& Cursor, uint32 Type, int64& OutInt, FString& OutString)
    {
        if (Type == GGUF_STRING)
        {
            OutString = Cursor.ReadString();
            return false;
        }
        if (Type != GGUF_ARRAY)
        {
            return ReadScalarAsInt(Cursor, Type, OutInt);
        }

        const uint32 ElemType = Cursor.Read<uint32>();
        const uint64 Count = Cursor.Read<uint64>();
        if (ElemType == GGUF_STRING)
        {
            for (uint64 Index = 0; Index < Count && !Cursor.Failed(); ++Index)
            {
                Cursor.SkipString();
            }
            return false;
        }

        const uint64 Size = ScalarSize(ElemType);
        if (Size == 0)
        {
            Cursor.Fail();
            return false;
        }
        if (Count > 0 && Count <= 4096 && ElemType != GGUF_FLOAT32 && ElemType != GGUF_FLOAT64)
        {
            int64 MaxValue = 0;
            for (uint64 Index = 0; Index < Count; ++Index)
            {
                int64 Item = 0;
                ReadScalarAsInt(Cursor, ElemType, Item);
                MaxValue = FMath::Max(MaxValue, Item);
            }
            OutInt = MaxValue;
            return true;
        }
        Cursor.Skip(Size * Count);
        return false;
    }

    constexpr uint64 FnvOffset = 14695981039346656037ull;
    constexpr uint64 FnvPrime = 1099511628211ull;

    uint64 Fnv1a(uint64 Hash, const uint8* Data, uint64 Num)
    {
        for (uint64 Index = 0; Index < Num; ++Index)
        {
            Hash = (Hash ^ Data[Index]) * FnvPrime;
        }
        return Hash;
    }

    // tokenizer.ggml.tokens: counts the tokens and hashes their texts where they lie in the header buffer (no string is
    // built). llama.cpp checks ids 5 and up, over the smaller vocabulary, with up to 128 tokens of difference: the hash
    // of every prefix that drops 0 to 128 tokens at the end is kept.
    void ReadTokenTexts(FCursor& Cursor, FUEAssistGgufInfo& Info)
    {
        const uint32 ElemType = Cursor.Read<uint32>();
        const uint64 Count = Cursor.Read<uint64>();
        if (ElemType != GGUF_STRING)
        {
            const uint64 Size = ScalarSize(ElemType);
            if (Size == 0)
            {
                Cursor.Fail();
            }
            else
            {
                Cursor.Skip(Size * Count);
            }
            return;
        }
        constexpr uint64 FirstCheckedId = 5;
        const uint64 Kept = FMath::Min<uint64>(Count, 128);
        TArray<uint64> Hashes;
        Hashes.SetNumZeroed(static_cast<int32>(Kept) + 1);
        uint64 Hash = FnvOffset;
        for (uint64 Index = 0; Index <= Count && !Cursor.Failed(); ++Index)
        {
            if (Index + Kept >= Count)
            {
                Hashes[static_cast<int32>(Count - Index)] = Hash;
            }
            if (Index == Count)
            {
                break;
            }
            const uint64 Len = Cursor.Read<uint64>();
            const uint8* Text = Cursor.ReadBytes(Len);
            if (Text && Index >= FirstCheckedId)
            {
                Hash = Fnv1a(Hash, reinterpret_cast<const uint8*>(&Len), sizeof(Len));
                Hash = Fnv1a(Hash, Text, Len);
            }
        }
        if (!Cursor.Failed())
        {
            Info.VocabSize = static_cast<int32>(FMath::Min<uint64>(Count, static_cast<uint64>(MAX_int32)));
            Info.VocabPrefixHashes = MoveTemp(Hashes);
        }
    }
}

namespace UEAssist::Gguf
{
    FUEAssistGgufInfo ParseHeader(const TArray<uint8>& Bytes, int64 TotalFileSize, bool& bOutNeedMoreData)
    {
        bOutNeedMoreData = false;
        FUEAssistGgufInfo Info;
        Info.FileSize = TotalFileSize;

        FCursor Cursor(Bytes);
        const uint32 Magic = Cursor.Read<uint32>();
        const uint32 Version = Cursor.Read<uint32>();
        if (Cursor.Failed())
        {
            bOutNeedMoreData = true;
            Info.Error = TEXT("GGUF header is truncated.");
            return Info;
        }
        if (Magic != 0x46554747u)
        {
            Info.Error = TEXT("Not a GGUF file.");
            return Info;
        }
        if (Version < 2)
        {
            Info.Error = TEXT("GGUF v1 is not supported.");
            return Info;
        }

        const uint64 TensorCount = Cursor.Read<uint64>();
        const uint64 KvCount = Cursor.Read<uint64>();

        TMap<FString, int64> Ints;
        TMap<FString, FString> Strings;
        for (uint64 Index = 0; Index < KvCount && !Cursor.Failed(); ++Index)
        {
            const FString Key = Cursor.ReadString();
            const uint32 Type = Cursor.Read<uint32>();
            // The token list is hashed in place rather than skipped: it decides whether a draft model fits this one.
            if (Type == GGUF_ARRAY && Key == TEXT("tokenizer.ggml.tokens"))
            {
                ReadTokenTexts(Cursor, Info);
                continue;
            }
            int64 IntValue = 0;
            FString StringValue;
            if (ReadValue(Cursor, Type, IntValue, StringValue))
            {
                Ints.Add(Key, IntValue);
            }
            else if (Type == GGUF_STRING)
            {
                Strings.Add(Key, StringValue);
            }
        }

        struct FTensor
        {
            bool bRepeating = false;
            uint64 Offset = 0;
        };
        TArray<FTensor> Tensors;
        for (uint64 Index = 0; Index < TensorCount && !Cursor.Failed(); ++Index)
        {
            const FString TensorName = Cursor.ReadString();
            const uint32 Dims = Cursor.Read<uint32>();
            Cursor.Skip(sizeof(uint64) * Dims);
            Cursor.Read<uint32>();
            FTensor Tensor;
            Tensor.bRepeating = TensorName.StartsWith(TEXT("blk."));
            if (Info.TensorRoots.Num() < 32)
            {
                Info.TensorRoots.AddUnique(UEAssist::Gguf::TensorRoot(TensorName));
            }
            Tensor.Offset = Cursor.Read<uint64>();
            Tensors.Add(Tensor);
        }

        if (Cursor.Failed())
        {
            bOutNeedMoreData = !Cursor.Malformed();
            Info.Error = Cursor.Malformed() ? TEXT("GGUF header is malformed.") : TEXT("GGUF header is truncated.");
            return Info;
        }

        Info.Architecture = Strings.FindRef(TEXT("general.architecture"));
        Info.Name = Strings.FindRef(TEXT("general.name"));
        Info.SizeLabel = Strings.FindRef(TEXT("general.size_label"));
        if (const FString* Template = Strings.Find(TEXT("tokenizer.chat_template")))
        {
            Info.bChatTemplate = true;
            Info.bThinking = Template->Contains(TEXT("<think>")) || Template->Contains(TEXT("enable_thinking")) || Template->Contains(TEXT("reasoning_content"));
        }
        Info.TokenizerModel = Strings.FindRef(TEXT("tokenizer.ggml.model"));
        auto GetTokenizerInt = [&Ints](const TCHAR* Key) -> int32
        {
            const int64* Found = Ints.Find(Key);
            return Found ? static_cast<int32>(*Found) : -1;
        };
        Info.BosTokenId = GetTokenizerInt(TEXT("tokenizer.ggml.bos_token_id"));
        Info.EosTokenId = GetTokenizerInt(TEXT("tokenizer.ggml.eos_token_id"));
        Info.AddBos = GetTokenizerInt(TEXT("tokenizer.ggml.add_bos_token"));
        Info.AddEos = GetTokenizerInt(TEXT("tokenizer.ggml.add_eos_token"));
        const FString Arch = Info.Architecture;
        auto GetInt = [&Ints, &Arch](const TCHAR* Suffix) -> int32
        {
            const int64* Found = Ints.Find(Arch + TEXT(".") + Suffix);
            return Found ? static_cast<int32>(*Found) : 0;
        };

        Info.BlockCount = GetInt(TEXT("block_count"));
        Info.ContextLength = GetInt(TEXT("context_length"));
        Info.EmbeddingLength = GetInt(TEXT("embedding_length"));
        Info.HeadCount = GetInt(TEXT("attention.head_count"));
        Info.HeadCountKv = GetInt(TEXT("attention.head_count_kv"));
        Info.KeyLength = GetInt(TEXT("attention.key_length"));
        Info.ValueLength = GetInt(TEXT("attention.value_length"));
        Info.ExpertCount = GetInt(TEXT("expert_count"));
        Info.ExpertUsedCount = GetInt(TEXT("expert_used_count"));

        if (Info.HeadCountKv <= 0)
        {
            Info.HeadCountKv = Info.HeadCount;
        }
        if (Info.KeyLength <= 0 && Info.HeadCount > 0)
        {
            Info.KeyLength = Info.EmbeddingLength / Info.HeadCount;
        }
        if (Info.ValueLength <= 0)
        {
            Info.ValueLength = Info.KeyLength;
        }

        const int64* AlignmentValue = Ints.Find(TEXT("general.alignment"));
        const uint64 Alignment = (AlignmentValue && *AlignmentValue > 0) ? static_cast<uint64>(*AlignmentValue) : 32;
        const uint64 DataStart = ((Cursor.Tell() + Alignment - 1) / Alignment) * Alignment;
        const uint64 DataSize = TotalFileSize > static_cast<int64>(DataStart) ? static_cast<uint64>(TotalFileSize) - DataStart : 0;

        // Tensor sizes come from the gaps between data offsets, so no per-quantization size table is needed.
        Tensors.Sort([](const FTensor& A, const FTensor& B) { return A.Offset < B.Offset; });
        for (int32 Index = 0; Index < Tensors.Num(); ++Index)
        {
            const uint64 End = Tensors.IsValidIndex(Index + 1) ? Tensors[Index + 1].Offset : DataSize;
            const int64 Size = End > Tensors[Index].Offset ? static_cast<int64>(End - Tensors[Index].Offset) : 0;
            (Tensors[Index].bRepeating ? Info.RepeatingLayerBytes : Info.NonRepeatingBytes) += Size;
        }

        Info.bValid = Info.BlockCount > 0;
        if (!Info.bValid)
        {
            Info.Error = TEXT("GGUF header has no block_count.");
        }
        return Info;
    }

    FString TensorRoot(const FString& TensorName)
    {
        TArray<FString> Parts;
        TensorName.ParseIntoArray(Parts, TEXT("."), true);
        if (Parts.Num() == 0)
        {
            return FString();
        }
        static const TCHAR* const TwoLevel[] = { TEXT("model"), TEXT("v"), TEXT("mm"), TEXT("cond_stage_model"), TEXT("conditioner"), TEXT("text_encoders"), TEXT("transformer") };
        for (const TCHAR* Prefix : TwoLevel)
        {
            if (Parts[0] == Prefix && Parts.Num() > 2)
            {
                return Parts[0] + TEXT(".") + Parts[1];
            }
        }
        return Parts[0];
    }

    FUEAssistGgufInfo ReadInfo(const FString& Path)
    {
        const int64 FileSize = IFileManager::Get().FileSize(*Path);
        if (FileSize <= 0)
        {
            FUEAssistGgufInfo Missing;
            Missing.Error = TEXT("GGUF file not found.");
            return Missing;
        }

        TUniquePtr<FArchive> Reader(IFileManager::Get().CreateFileReader(*Path));
        if (!Reader)
        {
            FUEAssistGgufInfo Unreadable;
            Unreadable.Error = TEXT("GGUF file cannot be opened.");
            return Unreadable;
        }

        // Tokenizer tables live in the header, so read progressively larger prefixes until it fits.
        int64 ChunkSize = 16ll * 1024 * 1024;
        const int64 MaxChunk = 512ll * 1024 * 1024;
        TArray<uint8> Bytes;
        while (true)
        {
            const int64 ToRead = FMath::Min(ChunkSize, FileSize);
            Bytes.SetNumUninitialized(static_cast<int32>(ToRead));
            Reader->Seek(0);
            Reader->Serialize(Bytes.GetData(), ToRead);

            bool bNeedMore = false;
            FUEAssistGgufInfo Info = ParseHeader(Bytes, FileSize, bNeedMore);
            if (!bNeedMore || ToRead >= FileSize || ChunkSize >= MaxChunk)
            {
                return Info;
            }
            ChunkSize = FMath::Min(ChunkSize * 4, MaxChunk);
        }
    }
}
