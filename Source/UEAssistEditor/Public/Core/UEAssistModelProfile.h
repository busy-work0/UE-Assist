#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

/**
 * What UE Assist knows about one local model: facts read from the GGUF file, and the results of a calibration run
 * on this PC (format compliance, tool choice, speed). Agent policies and extensions read it to adapt to the model.
 *
 * Reliability is the posterior mean of a Beta(1, 1) prior updated with the calibration trials (Laplace's rule of
 * succession): (passes + 1) / (trials + 2). With no trial it is 0.5 (unknown), never 0 or 1 from a few samples.
 */
struct UEASSISTEDITOR_API FUEAssistModelProfile
{
    FString Path;
    int64 FileSize = 0;
    FString Architecture;
    double Billions = 0.0;
    int32 ContextLength = 0;
    bool bVision = false;
    bool bMoE = false;
    bool bThinking = false;

    bool bCalibrated = false;
    int32 FormatTrials = 0;
    int32 FormatPasses = 0;
    int32 ToolTrials = 0;
    int32 ToolPasses = 0;
    double TokensPerSecond = 0.0;
    FDateTime CalibratedAt;

    double FormatReliability() const { return (FormatPasses + 1.0) / (FormatTrials + 2.0); }
    double ToolReliability() const { return (ToolPasses + 1.0) / (ToolTrials + 2.0); }
    // Both are needed for an agent step: the product of the two rates.
    double AgentReliability() const { return FormatReliability() * ToolReliability(); }
    // "large" (>= 20B), "medium" (>= 7B), "small", or "unknown".
    FString SizeClass() const;
    // One line for the panel and the setup assistant.
    FString Describe() const;

    TSharedRef<FJsonObject> ToJson() const;
    static bool FromJson(const TSharedPtr<FJsonObject>& Json, FUEAssistModelProfile& Out);
};

namespace UEAssist::ModelProfiles
{
    // Facts from the file only (no calibration).
    UEASSISTEDITOR_API FUEAssistModelProfile BuildStatic(const FString& ModelPath);
    // The stored calibrated profile when it matches the file (path and size), otherwise the static one.
    UEASSISTEDITOR_API FUEAssistModelProfile Get(const FString& ModelPath);
    UEASSISTEDITOR_API void Store(const FUEAssistModelProfile& Profile);

    // Profiles live outside projects (user folder): they describe this PC and these model files.
    UEASSISTEDITOR_API FString GetStorePath();
    UEASSISTEDITOR_API void SetStorePathForTests(const FString& Path);
}
