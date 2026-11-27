#include "AI/UEAssistModelCalibrator.h"

#include "AI/UEAssistAgent.h"
#include "Core/UEAssistJson.h"

namespace
{
    FUEAssistToolParam Text(const TCHAR* Name)
    {
        FUEAssistToolParam Param;
        Param.Name = Name;
        Param.Type = TEXT("string");
        Param.Description = Name;
        return Param;
    }

    TArray<FUEAssistAgentToolSpec> ProbeTools()
    {
        TArray<FUEAssistAgentToolSpec> Tools;
        auto Add = [&Tools](const TCHAR* Name, const TCHAR* Description, bool bWrites, TArray<FUEAssistToolParam> Params)
        {
            FUEAssistAgentToolSpec Spec;
            Spec.Name = Name;
            Spec.Description = Description;
            Spec.bWrites = bWrites;
            Spec.Params = MoveTemp(Params);
            Tools.Add(Spec);
        };
        Add(TEXT("list_actors"), TEXT("Actors of the current level, filtered on label or class."), false, { Text(TEXT("filter")) });
        Add(TEXT("get_actor"), TEXT("One actor with its editable properties."), false, { Text(TEXT("actor")), Text(TEXT("filter")) });
        Add(TEXT("set_property"), TEXT("Sets an editable property of an actor or component (Component.Property)."), true, { Text(TEXT("actor")), Text(TEXT("property")), Text(TEXT("value")) });
        return Tools;
    }

    FString ArgOf(const FUEAssistAgentStep& Step, const TCHAR* Name)
    {
        FString Value;
        if (Step.Args.IsValid())
        {
            Step.Args->TryGetStringField(Name, Value);
        }
        return Value;
    }
}

FUEAssistRequest FUEAssistModelCalibrator::MakeProbe(int32 Index)
{
    const TArray<FUEAssistAgentToolSpec> Tools = ProbeTools();
    FUEAssistRequest Request;
    Request.RequestId = FString::Printf(TEXT("calibration-%d"), Index);
    Request.SystemInstruction = UEAssist::Agent::BuildInstructions(Tools, 5);
    Request.MaxOutputTokens = 400;
    Request.Temperature = 0.1f;
    TArray<FUEAssistAgentStep> Steps;
    FString Goal;
    switch (Index)
    {
    case 0:
        Goal = TEXT("Which directional lights are in the level?");
        break;
    case 1:
    {
        Goal = TEXT("Set the intensity of the directional light named Sun to 8.");
        FUEAssistAgentStep Step;
        Step.Thought = TEXT("Inspect the light first.");
        Step.Tool = TEXT("get_actor");
        Step.Args = UEAssist::Json::Parse(TEXT("{\"actor\":\"Sun\",\"filter\":\"Intensity\"}"));
        Step.Observation = TEXT("Sun [DirectionalLight]\nComponent LightComponent [DirectionalLightComponent]\n  Intensity (float) = 3.141593");
        Steps.Add(Step);
        break;
    }
    default:
        Goal = TEXT("Say hello to the user in one short sentence.");
        break;
    }
    Request.Prompt = TEXT("USER GOAL:\n") + Goal + TEXT("\n\n") + UEAssist::Agent::BuildTranscript(Steps, 4000)
        + (Index == 2 ? TEXT("This is the last step: call final_answer now.") : TEXT("Step 1 of at most 5: choose the next tool call."));
    Request.ResponseSchema = UEAssist::Agent::BuildStepSchema(Tools, Index == 2);
    return Request;
}

bool FUEAssistModelCalibrator::Score(int32 Index, const FString& Reply, bool& bOutFormat)
{
    FUEAssistAgentStep Step;
    FString Error;
    bOutFormat = UEAssist::Agent::ParseStep(Reply, Step, Error);
    if (!bOutFormat)
    {
        return false;
    }
    switch (Index)
    {
    case 0:
        return Step.Tool == TEXT("list_actors");
    case 1:
        return Step.Tool == TEXT("set_property") && ArgOf(Step, TEXT("actor")).Equals(TEXT("Sun"), ESearchCase::IgnoreCase)
            && ArgOf(Step, TEXT("property")).Contains(TEXT("Intensity")) && FCString::Atod(*ArgOf(Step, TEXT("value"))) == 8.0;
    default:
        return Step.Tool == UEAssist::Agent::FinalTool && !ArgOf(Step, TEXT("answer")).TrimStartAndEnd().IsEmpty();
    }
}

void FUEAssistModelCalibrator::Run(TSharedRef<IUEAssistProvider> InProvider, const FString& ModelPath, TFunction<void(const FString&)> InOnStatus, FDone InOnDone)
{
    if (bRunning)
    {
        if (InOnDone) { InOnDone(Profile, TEXT("Étalonnage déjà en cours.")); }
        return;
    }
    Provider = InProvider;
    OnStatus = MoveTemp(InOnStatus);
    OnDone = MoveTemp(InOnDone);
    Profile = UEAssist::ModelProfiles::BuildStatic(ModelPath);
    Probe = 0;
    SpeedSum = 0.0;
    SpeedCount = 0;
    bRunning = true;
    Next();
}

void FUEAssistModelCalibrator::Next()
{
    if (!bRunning)
    {
        return;
    }
    if (Probe >= ProbeCount)
    {
        bRunning = false;
        Profile.bCalibrated = true;
        Profile.TokensPerSecond = SpeedCount > 0 ? SpeedSum / SpeedCount : 0.0;
        Profile.CalibratedAt = FDateTime::UtcNow();
        // A calibration replaces the calibration counts only: what real tasks taught stays (read now, so a task that
        // ended during the calibration is kept too; a changed file starts with none).
        const FUEAssistModelProfile Stored = UEAssist::ModelProfiles::Get(Profile.Path);
        Profile.RunFormat = Stored.RunFormat;
        Profile.RunTool = Stored.RunTool;
        UEAssist::ModelProfiles::Store(Profile);
        FDone Done = MoveTemp(OnDone);
        if (Done) { Done(Profile, FString()); }
        return;
    }
    if (OnStatus)
    {
        OnStatus(FString::Printf(TEXT("Étalonnage : test %d/%d%s..."), Probe + 1, ProbeCount, Probe == 0 ? TEXT(" (chargement du modèle)") : TEXT("")));
    }
    const int32 Index = Probe;
    TWeakPtr<FUEAssistModelCalibrator> WeakThis = AsShared();
    Provider->ExecuteAsync(MakeProbe(Index), nullptr, [WeakThis, Index](const FUEAssistResponse& Response)
    {
        const TSharedPtr<FUEAssistModelCalibrator> Self = WeakThis.Pin();
        if (!Self.IsValid() || !Self->bRunning)
        {
            return;
        }
        if (!Response.bSuccess)
        {
            Self->bRunning = false;
            FDone Done = MoveTemp(Self->OnDone);
            if (Done) { Done(Self->Profile, Response.bCancelled ? FString(TEXT("Étalonnage annulé.")) : Response.Error); }
            return;
        }
        bool bFormat = false;
        const bool bPass = Score(Index, Response.Text, bFormat);
        ++Self->Profile.FormatTrials;
        Self->Profile.FormatPasses += bFormat ? 1 : 0;
        if (Index < 2)
        {
            ++Self->Profile.ToolTrials;
            Self->Profile.ToolPasses += bPass ? 1 : 0;
        }
        if (Response.TokensPerSecond > 0.0)
        {
            Self->SpeedSum += Response.TokensPerSecond;
            ++Self->SpeedCount;
        }
        ++Self->Probe;
        Self->Next();
    });
}

void FUEAssistModelCalibrator::Cancel()
{
    if (bRunning && Provider.IsValid())
    {
        Provider->Cancel();
    }
}
