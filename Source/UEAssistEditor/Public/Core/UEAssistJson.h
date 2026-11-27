#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

namespace UEAssist::Json
{
    UEASSISTEDITOR_API TSharedPtr<FJsonObject> Parse(const FString& Text);
    UEASSISTEDITOR_API FString Serialize(const TSharedRef<FJsonObject>& Object);
    // Writes Path.tmp, then replaces Path with it, so a crash mid-write never truncates the file. Falls back to a direct
    // write when the move fails (file locked by another program). UTF-8 without BOM.
    UEASSISTEDITOR_API bool SaveFile(const FString& Path, const TSharedRef<FJsonObject>& Object);

    // Dotted path lookup ("content.video_url", "data.0.url").
    UEASSISTEDITOR_API TSharedPtr<FJsonValue> GetPath(const TSharedPtr<FJsonObject>& Root, const FString& DottedPath);
    UEASSISTEDITOR_API FString GetPathString(const TSharedPtr<FJsonObject>& Root, const FString& DottedPath);

    // Replaces {{name}} placeholders in every string value. A string that is exactly a numeric placeholder becomes a number.
    UEASSISTEDITOR_API TSharedPtr<FJsonValue> SubstitutePlaceholders(const TSharedPtr<FJsonValue>& Value, const TMap<FString, FString>& Texts, const TMap<FString, double>& Numbers);
    UEASSISTEDITOR_API FString SubstituteText(const FString& Text, const TMap<FString, FString>& Texts);
    UEASSISTEDITOR_API bool ContainsPlaceholder(const TSharedPtr<FJsonValue>& Value, const FString& Name);

    // Returns the first balanced {...} block, for models that wrap JSON in prose or code fences.
    UEASSISTEDITOR_API FString ExtractObjectText(const FString& Text);

    // Human-readable message from an API error body ({"error":{"message":...}} and variants).
    UEASSISTEDITOR_API FString DescribeApiError(const FString& Body);
}
