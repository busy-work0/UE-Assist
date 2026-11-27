#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

enum class EUEAssistTaskClass : uint8
{
    General,
    Planning,
    Code,
    Debug,
    Review,
    MediaImage,
    MediaVideo
};

enum class EUEAssistEngine : uint8
{
    Local,
    Online,
    // Picks local or online from measured success rates (capability scores).
    Auto
};

enum class EUEAssistWorkType : uint8
{
    TextCode,
    UnrealActions,
    PythonScript,
    CppCode,
    Image,
    Video,
    Model3D
};

enum class EUEAssistRoute : uint8
{
    Auto,
    Director,
    Coder,
    LocalTeam
};

struct FUEAssistRequest
{
    FString RequestId;
    FString Prompt;
    FString SystemInstruction;
    int32 MaxOutputTokens = 2048;
    float Temperature = 0.2f;
    // When set, the answer must be a JSON document following this schema.
    TSharedPtr<FJsonObject> ResponseSchema;
};

struct FUEAssistUsage
{
    int64 InputTokens = 0;
    int64 OutputTokens = 0;
    int64 CacheReadTokens = 0;
    int64 CacheWriteTokens = 0;
    double CostUsd = 0.0;

    void Accumulate(const FUEAssistUsage& Other)
    {
        InputTokens += Other.InputTokens;
        OutputTokens += Other.OutputTokens;
        CacheReadTokens += Other.CacheReadTokens;
        CacheWriteTokens += Other.CacheWriteTokens;
        CostUsd += Other.CostUsd;
    }
};

struct FUEAssistResponse
{
    bool bSuccess = false;
    bool bCancelled = false;
    FString Text;
    FString Error;
    FString Warning;
    FString ProviderId;
    FString Model;
    double DurationSeconds = 0.0;
    double TokensPerSecond = 0.0;
    FUEAssistUsage Usage;
};

using FUEAssistChunkCallback = TFunction<void(const FString&)>;
using FUEAssistCompletionCallback = TFunction<void(const FUEAssistResponse&)>;
using FUEAssistStatusCallback = TFunction<void(const FString&)>;

inline const TCHAR* LexToString(EUEAssistTaskClass TaskClass)
{
    switch (TaskClass)
    {
    case EUEAssistTaskClass::Planning: return TEXT("Planning");
    case EUEAssistTaskClass::Code: return TEXT("Code");
    case EUEAssistTaskClass::Debug: return TEXT("Debug");
    case EUEAssistTaskClass::Review: return TEXT("Review");
    case EUEAssistTaskClass::MediaImage: return TEXT("MediaImage");
    case EUEAssistTaskClass::MediaVideo: return TEXT("MediaVideo");
    default: return TEXT("General");
    }
}

inline const TCHAR* LexToString(EUEAssistWorkType WorkType)
{
    switch (WorkType)
    {
    case EUEAssistWorkType::UnrealActions: return TEXT("actions");
    case EUEAssistWorkType::PythonScript: return TEXT("python");
    case EUEAssistWorkType::CppCode: return TEXT("cpp");
    case EUEAssistWorkType::Image: return TEXT("image");
    case EUEAssistWorkType::Video: return TEXT("video");
    case EUEAssistWorkType::Model3D: return TEXT("3d");
    default: return TEXT("text");
    }
}

inline const TCHAR* LexToString(EUEAssistEngine Engine)
{
    switch (Engine)
    {
    case EUEAssistEngine::Online: return TEXT("online");
    case EUEAssistEngine::Auto: return TEXT("auto");
    default: return TEXT("local");
    }
}
