#include "Runtime/UEAssistHostTrust.h"

#include "HAL/PlatformProcess.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Runtime/UEAssistConfirm.h"
#include "Runtime/UEAssistRunLogger.h"

namespace UEAssist::HostTrust
{
    namespace
    {
        FString& TrustFileOverride()
        {
            static FString Path;
            return Path;
        }

        TArray<FString> LoadTrusted()
        {
            TArray<FString> Lines;
            FFileHelper::LoadFileToStringArray(Lines, *GetTrustFilePath());
            for (FString& Line : Lines)
            {
                Line = Line.TrimStartAndEnd().ToLower();
            }
            Lines.RemoveAll([](const FString& Line) { return Line.IsEmpty() || Line.StartsWith(TEXT("#")); });
            return Lines;
        }
    }

    FString GetTrustFilePath()
    {
        // Outside every project: <user settings>/UEAssist/trusted_hosts.txt (e.g. %LOCALAPPDATA%\UEAssist on Windows).
        return TrustFileOverride().IsEmpty()
            ? FPaths::Combine(FPlatformProcess::UserSettingsDir(), TEXT("UEAssist"), TEXT("trusted_hosts.txt"))
            : TrustFileOverride();
    }

    void SetTrustFileForTests(const FString& Path)
    {
        TrustFileOverride() = Path;
    }

    FString HostOf(const FString& Url)
    {
        FString Rest = Url.TrimStartAndEnd();
        int32 Scheme = Rest.Find(TEXT("://"));
        if (Scheme != INDEX_NONE)
        {
            Rest.RightChopInline(Scheme + 3);
        }
        int32 End = INDEX_NONE;
        for (const TCHAR Separator : { TEXT('/'), TEXT('?'), TEXT('#') })
        {
            int32 Position = INDEX_NONE;
            if (Rest.FindChar(Separator, Position) && (End == INDEX_NONE || Position < End))
            {
                End = Position;
            }
        }
        if (End != INDEX_NONE)
        {
            Rest.LeftInline(End);
        }
        // Credentials in the URL ("user@host") never decide the host.
        int32 At = INDEX_NONE;
        if (Rest.FindLastChar(TEXT('@'), At))
        {
            Rest.RightChopInline(At + 1);
        }
        if (Rest.StartsWith(TEXT("[")))
        {
            int32 Close = INDEX_NONE;
            return Rest.FindChar(TEXT(']'), Close) ? Rest.Mid(1, Close - 1).ToLower() : Rest.ToLower();
        }
        int32 Colon = INDEX_NONE;
        if (Rest.FindChar(TEXT(':'), Colon))
        {
            Rest.LeftInline(Colon);
        }
        return Rest.ToLower();
    }

    bool IsLoopback(const FString& Host)
    {
        return Host == TEXT("localhost") || Host == TEXT("127.0.0.1") || Host == TEXT("::1");
    }

    bool IsOfficial(const FString& Host)
    {
        return Host == TEXT("api.anthropic.com") || Host == TEXT("api.openai.com");
    }

    bool IsTrusted(const FString& Host)
    {
        return IsLoopback(Host) || IsOfficial(Host) || LoadTrusted().Contains(Host);
    }

    bool ConfirmKeyDestination(const FString& KeyName, const FString& Url, FString& OutReason)
    {
        const FString Host = HostOf(Url);
        if (Host.IsEmpty())
        {
            OutReason = FString::Printf(TEXT("Adresse de serveur invalide : %s"), *Url);
            return false;
        }
        if (IsTrusted(Host))
        {
            return true;
        }
        const FText Message = FText::FromString(FString::Printf(TEXT(
            "La clé API « %s » va être envoyée au serveur :\n\n    %s\n\n"
            "Ce n'est ni un serveur officiel connu, ni un serveur que tu as déjà accepté. Si ce réglage vient d'un projet "
            "téléchargé ou partagé, il peut s'agir d'une tentative de vol de clé.\n\nFaire confiance à ce serveur ?"), *KeyName, *Host));
        if (!UEAssist::Confirm(NSLOCTEXT("UEAssistHostTrust", "Title", "Envoyer une clé API"), Message))
        {
            OutReason = FString::Printf(TEXT("Envoi de la clé %s à %s refusé (serveur non approuvé)."), *KeyName, *Host);
            FUEAssistRunLogger::Append(OutReason);
            return false;
        }
        const FString Path = GetTrustFilePath();
        TArray<FString> Lines = LoadTrusted();
        Lines.AddUnique(Host);
        FFileHelper::SaveStringArrayToFile(Lines, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
        FUEAssistRunLogger::Append(FString::Printf(TEXT("Serveur approuvé pour les clés API : %s (%s)."), *Host, *Path));
        return true;
    }
}
