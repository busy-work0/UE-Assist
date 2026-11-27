#pragma once

#include "CoreMinimal.h"

namespace UEAssist::MediaKind
{
    inline const TCHAR* Image = TEXT("image");
    inline const TCHAR* Video = TEXT("video");
    inline const TCHAR* Model3D = TEXT("3d");
}

struct FUEAssistMediaResult
{
    bool bSuccess = false;
    bool bCancelled = false;
    // "image", "video" or "3d".
    FString Kind = UEAssist::MediaKind::Image;
    FString Error;
    TArray<FString> Files;
    FString Source;
    FString Model;
    FString License;
};

using FUEAssistMediaCallback = TFunction<void(const FUEAssistMediaResult&)>;
