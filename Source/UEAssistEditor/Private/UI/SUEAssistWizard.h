#pragma once

#include "CoreMinimal.h"
#include "UEAssistSettings.h"
#include "Widgets/SCompoundWidget.h"

class FAgentOrchestrator;
class FLocalLlamaServer;
class SEditableTextBox;
class SWindow;
template<typename OptionType> class SComboBox;

/**
 * First-run assistant: detects the GPU, finds llama-server and the GGUF models, estimates how each
 * model fits in VRAM, recommends a profile and a model, then applies a rule preset. Also reachable from the panel.
 */
class SUEAssistWizard : public SCompoundWidget
{
public:
    struct FModelRow
    {
        FString Path;
        FString Label;
        double SizeGB = 0.0;
        int32 GpuLayers = -1;
        int32 TotalLayers = 0;
        bool bFullyOnGpu = false;
    };
    using FModelRowPtr = TSharedPtr<FModelRow>;

    SLATE_BEGIN_ARGS(SUEAssistWizard) {}
        SLATE_ARGUMENT(TSharedPtr<FAgentOrchestrator>, Orchestrator)
        SLATE_ARGUMENT(TWeakPtr<SWindow>, Window)
    SLATE_END_ARGS()

    void Construct(const FArguments& InArgs);

    static void Open(TSharedPtr<FAgentOrchestrator> Orchestrator);
    // True when the plugin cannot run a local model yet and the assistant was never completed.
    static bool ShouldOpenAtStartup();

    // Exposed for tests: model recommendation from the VRAM estimate.
    static int32 PickRecommended(const TArray<FModelRowPtr>& Rows);
    static EUEAssistPerformanceProfile RecommendProfile(int64 TotalVramMiB);
    static TArray<FString> FindLlamaServerCandidates();
    static TArray<FString> FindModelFolderCandidates();
    // File dialog for a .gguf anywhere on the PC (also used by the panel). False when cancelled.
    static bool BrowseForModel(const TSharedPtr<SWidget>& Parent, const FString& StartDir, FString& OutPath);

private:
    void DetectHardware();
    void DetectServer();
    void ScanModels();
    FModelRowPtr MakeModelRow(const FString& File) const;
    FReply OnPickModel();
    // Runs a download script of Tools/ in a visible PowerShell window, after confirmation.
    void RunToolScript(const FString& Script, const FString& Arguments, bool bStopLocalModel);
    FReply OnTestModel();
    FReply OnFinish();
    FReply OnLater();
    void CloseWindow();

    TSharedPtr<FAgentOrchestrator> Orchestrator;
    TWeakPtr<SWindow> Window;

    TSharedPtr<SEditableTextBox> ServerPathBox;
    TSharedPtr<SEditableTextBox> ModelsDirBox;
    TSharedPtr<SEditableTextBox> RootBox;
    TSharedPtr<SComboBox<FModelRowPtr>> ModelCombo;
    TArray<FModelRowPtr> ModelRows;
    FModelRowPtr SelectedModel;

    FString HardwareLine;
    FString ServerLine;
    FString ModelsLine;
    FString RecommendationLine;
    FString TestLine;
    int64 GpuTotalMiB = 0;
    int64 GpuFreeMiB = -1;
    EUEAssistPerformanceProfile Profile = EUEAssistPerformanceProfile::Balanced;
    EUEAssistRulePreset Preset = EUEAssistRulePreset::Standard;
    bool bAllowOnline = false;
    FString TestTaskId;
    TSharedPtr<class FUEAssistModelCalibrator> Calibrator;
};
