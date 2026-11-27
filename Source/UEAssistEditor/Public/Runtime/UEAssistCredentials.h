#pragma once

#include "CoreMinimal.h"

enum class EUEAssistKeySource : uint8
{
    None,
    Environment,
    CredentialStore
};

/**
 * API keys never live in project files. Lookup order: environment variable, then the OS credential store
 * (Windows Credential Manager, entry "UE_ASSIST/<name>").
 */
class UEASSISTEDITOR_API FUEAssistCredentials
{
public:
    static FString Get(const FString& Name, EUEAssistKeySource* OutSource = nullptr);
    static bool Store(const FString& Name, const FString& Value, FString& OutError);
    static bool Remove(const FString& Name);
    static bool IsCredentialStoreAvailable();
    static FText DescribeSource(EUEAssistKeySource Source);
};
