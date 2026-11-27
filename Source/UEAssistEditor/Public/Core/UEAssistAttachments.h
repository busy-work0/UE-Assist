#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonValue.h"
#include "UEAssistTypes.h"

/**
 * Files joined to a request (documents, source files, images, PDF) and the chat messages built from them.
 * Text files go into the message; images go to vision models; PDF go to online providers that read them.
 */
namespace UEAssist::Attachments
{
    // Per-file limits: longer text is cut (and marked as cut), larger images and PDF are refused.
    constexpr int32 MaxTextChars = 60000;
    constexpr int64 MaxImageBytes = 8 * 1024 * 1024;
    constexpr int64 MaxPdfBytes = 20 * 1024 * 1024;
    // Weight of one image in the history budget (characters).
    constexpr int32 ImageBudgetChars = 4000;

    UEASSISTEDITOR_API bool IsSupported(const FString& Path);
    // Filter for the desktop file dialog.
    UEASSISTEDITOR_API FString FileDialogFilter();
    UEASSISTEDITOR_API bool Load(const FString& Path, FUEAssistAttachment& Out, FString& OutError);

    // Message text: the prompt followed by the text attachments; images and PDF are only named here.
    UEASSISTEDITOR_API FString ComposeUserText(const FString& Prompt, const TArray<FUEAssistAttachment>& Attachments);

    // Chat Completions messages (llama-server, OpenAI-compatible). Images become image_url parts (data URI);
    // PDF become file parts when bAllowPdf (official OpenAI API), otherwise only their name is given.
    UEASSISTEDITOR_API TArray<TSharedPtr<FJsonValue>> BuildOpenAIMessages(const FUEAssistRequest& Request, bool bAllowPdf);
    // Anthropic Messages API: image and document blocks (the system prompt is sent apart).
    UEASSISTEDITOR_API TArray<TSharedPtr<FJsonValue>> BuildAnthropicMessages(const FUEAssistRequest& Request);

    UEASSISTEDITOR_API int32 EstimateChars(const FUEAssistTurn& Turn);
    // Drops the oldest turns until the history fits MaxChars. Returns the number of turns dropped.
    UEASSISTEDITOR_API int32 TrimHistory(TArray<FUEAssistTurn>& History, int32 MaxChars);

    UEASSISTEDITOR_API FString Describe(const TArray<FString>& Paths);
}
