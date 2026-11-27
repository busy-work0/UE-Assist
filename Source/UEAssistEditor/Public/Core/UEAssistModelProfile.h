#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Core/UEAssistReliability.h"

/**
 * What UE Assist knows about one local model: facts read from the GGUF file, and the results of a calibration run
 * on this PC (format compliance, tool choice, speed). Agent policies and extensions read it to adapt to the model.
 *
 * Reliability is the posterior mean of a Beta(1, 1) prior updated with the calibration trials and the steps of real
 * agent tasks (Laplace's rule of succession): (passes + 1) / (trials + 2). With no trial it is 0.5 (unknown), never
 * 0 or 1 from a few samples. Run evidence is exponentially forgotten (UEAssistReliability.h), so the estimate follows
 * a new llama.cpp build or new settings; the calibration counts are replaced by the next calibration.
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

    // What real agent tasks taught (local models), exponentially forgotten: see UEAssistReliability.h.
    FUEAssistEvidence RunFormat;
    FUEAssistEvidence RunTool;

    // Calibration trials and run evidence together; without run evidence, exactly the 0.8 values.
    double FormatReliability() const { return UEAssist::Reliability::Mean(FormatPasses + RunFormat.Passes, FormatTrials + RunFormat.Trials); }
    double ToolReliability() const { return UEAssist::Reliability::Mean(ToolPasses + RunTool.Passes, ToolTrials + RunTool.Trials); }
    // Both are needed for an agent step: the product of the two rates.
    double AgentReliability() const { return FormatReliability() * ToolReliability(); }
    // For policies: product of the two one-sided 95 % lower bounds (both hold together with >= 90 %). Low while little
    // is known about the model, so a few lucky steps do not earn it the full tool catalog.
    double AgentReliabilityLowerBound() const;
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
    // Adds a task's evidence to a profile in memory (what the agent policy sees during the task).
    UEASSISTEDITOR_API void Learn(FUEAssistModelProfile& Profile, const FUEAssistEvidence& Format, const FUEAssistEvidence& Tool);
    // Once per task: adds its evidence to the stored profile of Snapshot's file (Snapshot: the profile read when the
    // task started). Nothing is stored without evidence or when the file changed since. OutProfile: what was stored.
    UEASSISTEDITOR_API bool RecordRun(const FUEAssistModelProfile& Snapshot, const FUEAssistEvidence& Format, const FUEAssistEvidence& Tool, FUEAssistModelProfile* OutProfile = nullptr);

    // Profiles live outside projects (user folder): they describe this PC and these model files.
    UEASSISTEDITOR_API FString GetStorePath();
    UEASSISTEDITOR_API void SetStorePathForTests(const FString& Path);
}
