#pragma once

#include "CoreMinimal.h"
#include "AI/UEAssistProvider.h"
#include "Core/UEAssistModelProfile.h"

/**
 * Calibration of a model for the agent: three short probes with the real agent prompt and schema.
 *  1. tool choice: "which directional lights are in the level?" must call list_actors;
 *  2. write: after an observation showing the light, "set the intensity of Sun to 8" must call set_property on Sun,
 *     an Intensity property, value 8;
 *  3. final answer: on the last step, a non-empty final_answer.
 * Every reply counts as a format trial (valid step JSON), probes 1 and 2 as tool trials. The speed is the mean of the
 * measured generation speeds. Nothing is executed in Unreal.
 */
class UEASSISTEDITOR_API FUEAssistModelCalibrator : public TSharedFromThis<FUEAssistModelCalibrator>
{
public:
    using FDone = TFunction<void(const FUEAssistModelProfile& Profile, const FString& Error)>;

    void Run(TSharedRef<IUEAssistProvider> Provider, const FString& ModelPath, TFunction<void(const FString&)> OnStatus, FDone OnDone);
    void Cancel();
    bool IsRunning() const { return bRunning; }

    static constexpr int32 ProbeCount = 3;
    // Request of one probe (exposed for tests).
    static FUEAssistRequest MakeProbe(int32 Index);
    // Whether the reply of a probe passes: bOutFormat (valid step), return value (expected tool and arguments).
    static bool Score(int32 Index, const FString& Reply, bool& bOutFormat);

private:
    void Next();

    TSharedPtr<IUEAssistProvider> Provider;
    FUEAssistModelProfile Profile;
    TFunction<void(const FString&)> OnStatus;
    FDone OnDone;
    int32 Probe = 0;
    double SpeedSum = 0.0;
    int32 SpeedCount = 0;
    bool bRunning = false;
};
