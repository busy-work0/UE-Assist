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
    Model3D,
    // Chat where the model calls editor tools itself (read, inspect, change properties, scripts...).
    Agent
};

enum class EUEAssistRoute : uint8
{
    Auto,
    Director,
    Coder,
    LocalTeam
};

enum class EUEAssistAttachmentKind : uint8
{
    // Documents and source files: their text goes into the message.
    Text,
    // Read by vision models (local with a projector, online models).
    Image,
    // Sent as a document to online providers that read PDF.
    Pdf
};

/** File joined to a request as a reference. */
struct FUEAssistAttachment
{
    FString Name;
    FString Path;
    EUEAssistAttachmentKind Kind = EUEAssistAttachmentKind::Text;
    FString MimeType;
    // Text attachments.
    FString Text;
    bool bTruncated = false;
    // Images and PDF.
    FString Base64;
    int64 Bytes = 0;
};

/** One earlier exchange of a conversation, sent back so the model remembers it. */
struct FUEAssistTurn
{
    FString User;
    TArray<FUEAssistAttachment> Attachments;
    FString Assistant;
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
    // Files joined to this message.
    TArray<FUEAssistAttachment> Attachments;
    // Earlier exchanges of the conversation, oldest first.
    TArray<FUEAssistTurn> History;

    bool HasAttachmentOfKind(EUEAssistAttachmentKind Kind) const
    {
        auto Contains = [Kind](const TArray<FUEAssistAttachment>& List)
        {
            return List.ContainsByPredicate([Kind](const FUEAssistAttachment& Attachment) { return Attachment.Kind == Kind; });
        };
        if (Contains(Attachments))
        {
            return true;
        }
        for (const FUEAssistTurn& Turn : History)
        {
            if (Contains(Turn.Attachments))
            {
                return true;
            }
        }
        return false;
    }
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
    // Speculative decoding (llama-server timings draft_n / draft_n_accepted): 0 without a draft model.
    int32 DraftTokens = 0;
    int32 DraftAcceptedTokens = 0;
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
    case EUEAssistWorkType::Agent: return TEXT("agent");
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
