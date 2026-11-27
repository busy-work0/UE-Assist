#include "Runtime/UEAssistRunLogger.h"

#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"

DEFINE_LOG_CATEGORY(LogUEAssist);

namespace
{
    FCriticalSection& GetLogLock()
    {
        static FCriticalSection Lock;
        return Lock;
    }

    constexpr int64 MaxLogBytes = 5ll * 1024 * 1024;
}

FString FUEAssistRunLogger::GetLogDir()
{
    return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("UE_ASSIST"), TEXT("logs"));
}

FString FUEAssistRunLogger::GetLogPath()
{
    return FPaths::Combine(GetLogDir(), TEXT("UEAssist.log"));
}

void FUEAssistRunLogger::Append(const FString& Line)
{
    UE_LOG(LogUEAssist, Log, TEXT("%s"), *Line);

    FScopeLock Lock(&GetLogLock());
    const FString Path = GetLogPath();
    IFileManager& FileManager = IFileManager::Get();
    FileManager.MakeDirectory(*GetLogDir(), true);

    if (FileManager.FileSize(*Path) > MaxLogBytes)
    {
        const FString Previous = FPaths::Combine(GetLogDir(), TEXT("UEAssist.1.log"));
        FileManager.Delete(*Previous, false, true, true);
        FileManager.Move(*Previous, *Path, true, true);
    }

    const FString Entry = FString::Printf(TEXT("[%s] %s\n"), *FDateTime::Now().ToString(TEXT("%Y-%m-%d %H:%M:%S")), *Line);
    if (!FFileHelper::SaveStringToFile(Entry, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM, &FileManager, FILEWRITE_Append))
    {
        static bool bWarned = false;
        if (!bWarned)
        {
            bWarned = true;
            UE_LOG(LogUEAssist, Warning, TEXT("Cannot write the UE Assist run log to %s."), *Path);
        }
    }
}

void FUEAssistRunLogger::LogResponse(const FString& Route, const FUEAssistRequest& Request, const FUEAssistResponse& Response)
{
    FString Excerpt = Request.Prompt.Left(200).Replace(TEXT("\n"), TEXT(" "));
    if (Request.Prompt.Len() > 200)
    {
        Excerpt += TEXT("...");
    }

    Append(FString::Printf(
        TEXT("Request=%s Route=%s Provider=%s Model=%s Success=%s Cancelled=%s Duration=%.2fs Tokens(in=%lld out=%lld cache_read=%lld) Cost=$%.4f TokPerSec=%.1f Error=\"%s\" Prompt=\"%s\""),
        *Request.RequestId,
        *Route,
        *Response.ProviderId,
        *Response.Model,
        Response.bSuccess ? TEXT("true") : TEXT("false"),
        Response.bCancelled ? TEXT("true") : TEXT("false"),
        Response.DurationSeconds,
        Response.Usage.InputTokens,
        Response.Usage.OutputTokens,
        Response.Usage.CacheReadTokens,
        Response.Usage.CostUsd,
        Response.TokensPerSecond,
        *Response.Error,
        *Excerpt));
}
