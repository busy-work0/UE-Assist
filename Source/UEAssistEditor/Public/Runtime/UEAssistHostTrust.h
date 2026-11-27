#pragma once

#include "CoreMinimal.h"

/**
 * Where API keys may be sent. A project can ship provider files (UE_ASSIST/providers) and preset per-user settings
 * (Config/DefaultEditorPerProjectUserSettings.ini): without this check, an untrusted project could point a provider
 * at its own server and receive the user's key. A key goes only to:
 *  - the machine itself (localhost, 127.0.0.1, ::1);
 *  - the official API hosts (api.anthropic.com, api.openai.com);
 *  - hosts the user accepted, kept outside any project (user settings folder), so a project cannot preset them.
 * Any other host needs an explicit confirmation that names the key and the host.
 */
namespace UEAssist::HostTrust
{
    UEASSISTEDITOR_API FString HostOf(const FString& Url);
    UEASSISTEDITOR_API bool IsLoopback(const FString& Host);
    UEASSISTEDITOR_API bool IsOfficial(const FString& Host);
    UEASSISTEDITOR_API bool IsTrusted(const FString& Host);
    // True when the key may be sent to Url: trusted host, or the user accepts now (remembered). Game thread.
    // Unattended runs without a confirmation answer refuse unknown hosts.
    UEASSISTEDITOR_API bool ConfirmKeyDestination(const FString& KeyName, const FString& Url, FString& OutReason);

    // Trust file location (tests use a temporary file).
    UEASSISTEDITOR_API FString GetTrustFilePath();
    UEASSISTEDITOR_API void SetTrustFileForTests(const FString& Path);
}
