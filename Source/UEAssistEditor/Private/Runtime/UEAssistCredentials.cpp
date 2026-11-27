#include "Runtime/UEAssistCredentials.h"

#include "HAL/PlatformMisc.h"

#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#include "Windows/AllowWindowsPlatformTypes.h"
#include <wincred.h>
#include "Windows/HideWindowsPlatformTypes.h"
#endif

#define LOCTEXT_NAMESPACE "UEAssistCredentials"

namespace
{
    FString CredentialTarget(const FString& Name)
    {
        return TEXT("UE_ASSIST/") + Name;
    }
}

FString FUEAssistCredentials::Get(const FString& Name, EUEAssistKeySource* OutSource)
{
    if (OutSource)
    {
        *OutSource = EUEAssistKeySource::None;
    }
    if (Name.IsEmpty())
    {
        return FString();
    }

    const FString FromEnvironment = FPlatformMisc::GetEnvironmentVariable(*Name).TrimStartAndEnd();
    if (!FromEnvironment.IsEmpty())
    {
        if (OutSource)
        {
            *OutSource = EUEAssistKeySource::Environment;
        }
        return FromEnvironment;
    }

#if PLATFORM_WINDOWS
    PCREDENTIALW Credential = nullptr;
    const FString Target = CredentialTarget(Name);
    if (CredReadW(*Target, CRED_TYPE_GENERIC, 0, &Credential) && Credential)
    {
        const FUTF8ToTCHAR Converted(reinterpret_cast<const ANSICHAR*>(Credential->CredentialBlob), static_cast<int32>(Credential->CredentialBlobSize));
        FString Value(Converted.Length(), Converted.Get());
        CredFree(Credential);
        Value.TrimStartAndEndInline();
        if (!Value.IsEmpty())
        {
            if (OutSource)
            {
                *OutSource = EUEAssistKeySource::CredentialStore;
            }
            return Value;
        }
    }
#endif

    return FString();
}

bool FUEAssistCredentials::Store(const FString& Name, const FString& Value, FString& OutError)
{
#if PLATFORM_WINDOWS
    const FString Trimmed = Value.TrimStartAndEnd();
    if (Name.IsEmpty() || Trimmed.IsEmpty())
    {
        OutError = TEXT("Nom ou valeur de clé vide.");
        return false;
    }

    const FString Target = CredentialTarget(Name);
    const FTCHARToUTF8 Utf8(*Trimmed);
    CREDENTIALW Credential = {};
    Credential.Type = CRED_TYPE_GENERIC;
    Credential.TargetName = const_cast<LPWSTR>(*Target);
    Credential.UserName = const_cast<LPWSTR>(TEXT("UE_ASSIST"));
    Credential.CredentialBlobSize = static_cast<DWORD>(Utf8.Length());
    Credential.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<ANSICHAR*>(Utf8.Get()));
    Credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    if (!CredWriteW(&Credential, 0))
    {
        OutError = FString::Printf(TEXT("Écriture dans le coffre Windows impossible (code %u)."), static_cast<uint32>(::GetLastError()));
        return false;
    }
    return true;
#else
    OutError = TEXT("Coffre d'identifiants indisponible sur cette plateforme : utiliser une variable d'environnement.");
    return false;
#endif
}

bool FUEAssistCredentials::Remove(const FString& Name)
{
#if PLATFORM_WINDOWS
    const FString Target = CredentialTarget(Name);
    return CredDeleteW(*Target, CRED_TYPE_GENERIC, 0) != 0;
#else
    return false;
#endif
}

bool FUEAssistCredentials::IsCredentialStoreAvailable()
{
    return PLATFORM_WINDOWS != 0;
}

FText FUEAssistCredentials::DescribeSource(EUEAssistKeySource Source)
{
    switch (Source)
    {
    case EUEAssistKeySource::Environment: return LOCTEXT("SourceEnv", "trouvée (variable d'environnement)");
    case EUEAssistKeySource::CredentialStore: return LOCTEXT("SourceStore", "trouvée (coffre Windows)");
    default: return LOCTEXT("SourceNone", "absente");
    }
}

#undef LOCTEXT_NAMESPACE
