#include "SUEAssistWizard.h"

#include "AI/AgentOrchestrator.h"
#include "AI/UEAssistLlamaBuilds.h"
#include "Core/UEAssistGguf.h"
#include "Core/UEAssistTuning.h"
#include "Core/UEAssistProcess.h"
#include "AI/ProviderRegistry.h"
#include "AI/UEAssistModelCalibrator.h"
#include "DesktopPlatformModule.h"
#include "Modules/ModuleManager.h"
#include "Runtime/UEAssistConfirm.h"
#include "AI/LocalLlamaServer.h"
#include "UEAssistEditorModule.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "Misc/App.h"
#include "Misc/Paths.h"
#include "Styling/AppStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SWindow.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "UEAssistWizard"

namespace
{
    TSharedRef<SWidget> Heading(const FText& Text)
    {
        return SNew(STextBlock).Text(Text).Font(FAppStyle::GetFontStyle("HeadingExtraSmall"));
    }

    TSharedRef<SWidget> Note(TFunction<FString()> Getter)
    {
        return SNew(STextBlock)
            .Text_Lambda([Getter]() { return FText::FromString(Getter()); })
            .ColorAndOpacity(FSlateColor::UseSubduedForeground())
            .AutoWrapText(true);
    }

    TArray<FString> Drives()
    {
        TArray<FString> Result;
        for (TCHAR Letter = TEXT('C'); Letter <= TEXT('Z'); ++Letter)
        {
            const FString Root = FString::Printf(TEXT("%c:/"), Letter);
            if (IFileManager::Get().DirectoryExists(*Root))
            {
                Result.Add(Root);
            }
        }
        return Result;
    }

    bool ContainsGguf(const FString& Dir)
    {
        TArray<FString> Files;
        IFileManager::Get().FindFilesRecursive(Files, *Dir, TEXT("*.gguf"), true, false);
        return Files.Num() > 0;
    }

    FString BundledServerLine()
    {
        TArray<FString> Labels;
        for (const FUEAssistLlamaCandidate& Build : UEAssist::LlamaBuilds::GetCandidates(FString()))
        {
            Labels.Add(UEAssist::LlamaBuilds::Label(Build.Build));
        }
        if (Labels.IsEmpty())
        {
            // Fresh clone of the repository: the llama.cpp builds are downloaded separately.
            return TEXT("llama.cpp absent du plugin : lance Tools/Get-LlamaCpp.ps1 (télécharge les builds officiels CUDA et Vulkan dans ThirdParty/llama.cpp), ou indique un llama-server.exe ci-dessous.");
        }
        return FString::Printf(TEXT("llama.cpp intégré au plugin (%s) : rien à installer. CUDA pour une carte NVIDIA, Vulkan pour les autres, choisi au chargement du modèle. Champ vide = llama.cpp intégré."),
            *FString::Join(Labels, TEXT(" + ")));
    }
}

bool SUEAssistWizard::ShouldOpenAtStartup()
{
    const UUEAssistSettings* Settings = GetDefault<UUEAssistSettings>();
    if (Settings->bFirstRunWizardDone || FApp::IsUnattended() || IsRunningCommandlet() || GIsAutomationTesting || !FSlateApplication::IsInitialized())
    {
        return false;
    }
    return UEAssist::LlamaBuilds::GetCandidates(Settings->LlamaServerPath.FilePath).IsEmpty() || Settings->GetMainModel().IsEmpty();
}

void SUEAssistWizard::Open(TSharedPtr<FAgentOrchestrator> Orchestrator)
{
    if (!FSlateApplication::IsInitialized())
    {
        return;
    }
    TSharedRef<SWindow> Window = SNew(SWindow)
        .Title(LOCTEXT("WindowTitle", "UE Assist - Assistant de configuration"))
        .ClientSize(FVector2D(760.0f, 720.0f))
        .SupportsMinimize(false)
        .SupportsMaximize(false);
    Window->SetContent(SNew(SUEAssistWizard).Orchestrator(Orchestrator).Window(Window));
    FSlateApplication::Get().AddWindow(Window);
}

TArray<FString> SUEAssistWizard::FindLlamaServerCandidates()
{
    TArray<FString> Candidates;
    auto Add = [&Candidates](const FString& Path)
    {
        const FString Full = FPaths::ConvertRelativePathToFull(Path);
        if (FPaths::FileExists(Full))
        {
            Candidates.AddUnique(Full);
        }
    };
    Add(GetDefault<UUEAssistSettings>()->LlamaServerPath.FilePath);
    TArray<FString> PathDirs;
    FPlatformMisc::GetEnvironmentVariable(TEXT("PATH")).ParseIntoArray(PathDirs, TEXT(";"), true);
    for (const FString& Dir : PathDirs)
    {
        Add(FPaths::Combine(Dir.TrimQuotes(), TEXT("llama-server.exe")));
    }
    for (const FString& Drive : Drives())
    {
        for (const TCHAR* Sub : { TEXT("AI/llama.cpp"), TEXT("llama.cpp"), TEXT("AI/llama-cpp"), TEXT("AI"), TEXT("tools/llama.cpp") })
        {
            Add(FPaths::Combine(Drive, Sub, TEXT("llama-server.exe")));
        }
    }
    const FString LocalAppData = FPlatformMisc::GetEnvironmentVariable(TEXT("LOCALAPPDATA"));
    const FString UserProfile = FPlatformMisc::GetEnvironmentVariable(TEXT("USERPROFILE"));
    Add(FPaths::Combine(LocalAppData, TEXT("llama.cpp"), TEXT("llama-server.exe")));
    Add(FPaths::Combine(UserProfile, TEXT("llama.cpp"), TEXT("llama-server.exe")));
    return Candidates;
}

TArray<FString> SUEAssistWizard::FindModelFolderCandidates()
{
    TArray<FString> Candidates;
    auto Add = [&Candidates](const FString& Dir)
    {
        const FString Full = FPaths::ConvertRelativePathToFull(Dir);
        if (!Full.IsEmpty() && IFileManager::Get().DirectoryExists(*Full) && !Candidates.Contains(Full) && ContainsGguf(Full))
        {
            Candidates.Add(Full);
        }
    };
    Add(GetDefault<UUEAssistSettings>()->ModelsRootPath.Path);
    for (const FString& Drive : Drives())
    {
        for (const TCHAR* Sub : { TEXT("AI"), TEXT("models"), TEXT("AI/models"), TEXT("LLM") })
        {
            Add(FPaths::Combine(Drive, Sub));
        }
    }
    const FString UserProfile = FPlatformMisc::GetEnvironmentVariable(TEXT("USERPROFILE"));
    Add(FPaths::Combine(UserProfile, TEXT(".lmstudio"), TEXT("models")));
    Add(FPaths::Combine(UserProfile, TEXT(".cache"), TEXT("lm-studio"), TEXT("models")));
    Add(FPaths::Combine(UserProfile, TEXT("models")));
    return Candidates;
}

bool SUEAssistWizard::BrowseForModel(const TSharedPtr<SWidget>& Parent, const FString& StartDir, FString& OutPath)
{
    IDesktopPlatform* DesktopPlatform = FDesktopPlatformModule::Get();
    if (!DesktopPlatform || !FSlateApplication::IsInitialized())
    {
        return false;
    }
    TArray<FString> Files;
    const void* ParentWindow = FSlateApplication::Get().FindBestParentWindowHandleForDialogs(Parent);
    if (!DesktopPlatform->OpenFileDialog(ParentWindow, TEXT("Choisir un modèle GGUF"), StartDir, FString(), TEXT("Modèles GGUF (*.gguf)|*.gguf"), EFileDialogFlags::None, Files)
        || Files.IsEmpty())
    {
        return false;
    }
    OutPath = FPaths::ConvertRelativePathToFull(Files[0]);
    return true;
}

EUEAssistPerformanceProfile SUEAssistWizard::RecommendProfile(int64 TotalVramMiB)
{
    if (TotalVramMiB <= 0 || TotalVramMiB < 7000)
    {
        return EUEAssistPerformanceProfile::Fast;
    }
    return TotalVramMiB < 14000 ? EUEAssistPerformanceProfile::Balanced : EUEAssistPerformanceProfile::Quality;
}

int32 SUEAssistWizard::PickRecommended(const TArray<FModelRowPtr>& Rows)
{
    // Largest model that fits entirely in VRAM; otherwise the one with the largest share of layers on the GPU.
    int32 Best = INDEX_NONE;
    for (int32 Index = 0; Index < Rows.Num(); ++Index)
    {
        if (Rows[Index]->bFullyOnGpu && (Best == INDEX_NONE || Rows[Index]->SizeGB > Rows[Best]->SizeGB))
        {
            Best = Index;
        }
    }
    if (Best != INDEX_NONE)
    {
        return Best;
    }
    double BestShare = -1.0;
    for (int32 Index = 0; Index < Rows.Num(); ++Index)
    {
        const double Share = Rows[Index]->TotalLayers > 0 ? FMath::Max(0, Rows[Index]->GpuLayers) / static_cast<double>(Rows[Index]->TotalLayers) : 0.0;
        // Among equal shares, the smallest model is the fastest.
        if (Share > BestShare + 1e-6 || (FMath::IsNearlyEqual(Share, BestShare) && Best != INDEX_NONE && Rows[Index]->SizeGB < Rows[Best]->SizeGB))
        {
            BestShare = Share;
            Best = Index;
        }
    }
    return Best;
}

void SUEAssistWizard::Construct(const FArguments& InArgs)
{
    Orchestrator = InArgs._Orchestrator;
    Window = InArgs._Window;
    const UUEAssistSettings* Settings = GetDefault<UUEAssistSettings>();
    const UUEAssistProjectSettings* Rules = GetDefault<UUEAssistProjectSettings>();
    Preset = Rules->RulePreset == EUEAssistRulePreset::Custom ? EUEAssistRulePreset::Standard : Rules->RulePreset;
    bAllowOnline = Rules->bAllowOnlineProviders;
    Profile = Settings->PerformanceProfile;

    auto PresetBox = [this](EUEAssistRulePreset Value, const FText& Label, const FText& Description)
    {
        return SNew(SCheckBox)
            .Style(&FAppStyle::Get().GetWidgetStyle<FCheckBoxStyle>("RadioButton"))
            .IsChecked_Lambda([this, Value]() { return Preset == Value ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
            .OnCheckStateChanged_Lambda([this, Value](ECheckBoxState) { Preset = Value; })
            [
                SNew(SVerticalBox)
                + SVerticalBox::Slot().AutoHeight()[ SNew(STextBlock).Text(Label) ]
                + SVerticalBox::Slot().AutoHeight()[ SNew(STextBlock).Text(Description).ColorAndOpacity(FSlateColor::UseSubduedForeground()).AutoWrapText(true) ]
            ];
    };

    ChildSlot
    [
        SNew(SBorder)
        .Padding(12.0f)
        [
            SNew(SVerticalBox)
            + SVerticalBox::Slot().FillHeight(1.0f)
            [
                SNew(SScrollBox)
                + SScrollBox::Slot().Padding(0, 0, 0, 10)
                [
                    SNew(STextBlock)
                    .Text(LOCTEXT("Intro", "Trois étapes, environ une minute. Rien n'est téléchargé sans ton accord : l'assistant utilise ce qui est déjà sur ce PC. Tout reste modifiable ensuite dans les réglages."))
                    .AutoWrapText(true)
                ]

                // 1. Hardware and llama-server.
                + SScrollBox::Slot().Padding(0, 0, 0, 4)[ Heading(LOCTEXT("Step1", "1. Matériel et moteur local")) ]
                + SScrollBox::Slot().Padding(0, 0, 0, 4)[ Note([this]() { return HardwareLine; }) ]
                + SScrollBox::Slot().Padding(0, 0, 0, 4)
                [
                    SNew(SHorizontalBox)
                    + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 6, 0)[ SNew(STextBlock).Text(LOCTEXT("ServerPath", "llama-server.exe (optionnel)")) ]
                    + SHorizontalBox::Slot().FillWidth(1.0f)
                    [
                        SAssignNew(ServerPathBox, SEditableTextBox)
                        .Text(FText::FromString(Settings->LlamaServerPath.FilePath))
                        .HintText(LOCTEXT("ServerPathHint", "Vide : llama.cpp intégré au plugin"))
                    ]
                    + SHorizontalBox::Slot().AutoWidth().Padding(6, 0, 0, 0)
                    [
                        SNew(SButton)
                        .Text(LOCTEXT("Detect", "Détecter"))
                        .ToolTipText(LOCTEXT("DetectTip", "Cherche un autre llama.cpp déjà installé sur ce PC. Optionnel : le plugin embarque le sien."))
                        .OnClicked_Lambda([this]() { DetectServer(); return FReply::Handled(); })
                    ]
                ]
                + SScrollBox::Slot().Padding(0, 0, 0, 4)[ Note([this]() { return ServerLine; }) ]
                + SScrollBox::Slot().Padding(0, 0, 0, 12)
                [
                    SNew(SHorizontalBox)
                    + SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
                    [
                        SNew(SButton)
                        .Text(LOCTEXT("UpdateLlama", "Mettre à jour llama.cpp"))
                        .ToolTipText(LOCTEXT("UpdateLlamaTip", "Télécharge la dernière version officielle de llama.cpp (pour les modèles récents). Le modèle local est d'abord arrêté ; une fenêtre PowerShell montre le téléchargement."))
                        .OnClicked_Lambda([this]() { RunToolScript(TEXT("Get-LlamaCpp.ps1"), TEXT("-Tag latest"), true); return FReply::Handled(); })
                    ]
                    + SHorizontalBox::Slot().AutoWidth()
                    [
                        SNew(SButton)
                        .Text(LOCTEXT("InstallSd", "Installer la génération d'images"))
                        .ToolTipText(LOCTEXT("InstallSdTip", "Télécharge stable-diffusion.cpp (build Vulkan, environ 90 Mo) pour générer des images sur ce PC. Choisis ensuite un modèle image dans Réglages > Média > Image locale."))
                        .OnClicked_Lambda([this]() { RunToolScript(TEXT("Get-StableDiffusionCpp.ps1"), FString(), false); return FReply::Handled(); })
                    ]
                ]

                // 2. Models.
                + SScrollBox::Slot().Padding(0, 0, 0, 4)[ Heading(LOCTEXT("Step2", "2. Modèle local")) ]
                + SScrollBox::Slot().Padding(0, 0, 0, 4)
                [
                    SNew(SHorizontalBox)
                    + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 6, 0)[ SNew(STextBlock).Text(LOCTEXT("ModelsDir", "Dossier des GGUF")) ]
                    + SHorizontalBox::Slot().FillWidth(1.0f)[ SAssignNew(ModelsDirBox, SEditableTextBox).Text(FText::FromString(Settings->ModelsRootPath.Path)) ]
                    + SHorizontalBox::Slot().AutoWidth().Padding(6, 0, 0, 0)
                    [
                        SNew(SButton).Text(LOCTEXT("Scan", "Scanner")).OnClicked_Lambda([this]() { ScanModels(); return FReply::Handled(); })
                    ]
                    + SHorizontalBox::Slot().AutoWidth().Padding(6, 0, 0, 0)
                    [
                        SNew(SButton)
                        .Text(LOCTEXT("PickModel", "Fichier..."))
                        .ToolTipText(LOCTEXT("PickModelTip", "Choisir un modèle .gguf n'importe où sur ce PC."))
                        .OnClicked(this, &SUEAssistWizard::OnPickModel)
                    ]
                ]
                + SScrollBox::Slot().Padding(0, 0, 0, 4)
                [
                    SAssignNew(ModelCombo, SComboBox<FModelRowPtr>)
                    .OptionsSource(&ModelRows)
                    .OnGenerateWidget_Lambda([](FModelRowPtr Row) { return SNew(STextBlock).Text(FText::FromString(Row.IsValid() ? Row->Label : FString())); })
                    .OnSelectionChanged_Lambda([this](FModelRowPtr Row, ESelectInfo::Type) { if (Row.IsValid()) { SelectedModel = Row; } })
                    [
                        SNew(STextBlock).Text_Lambda([this]()
                        {
                            return SelectedModel.IsValid() ? FText::FromString(SelectedModel->Label) : LOCTEXT("NoModel", "Aucun modèle trouvé : indique le dossier puis Scanner, ou choisis un fichier.");
                        })
                    ]
                ]
                + SScrollBox::Slot().Padding(0, 0, 0, 4)[ Note([this]() { return ModelsLine; }) ]
                + SScrollBox::Slot().Padding(0, 0, 0, 4)
                [
                    SNew(STextBlock)
                    .Text_Lambda([this]() { return FText::FromString(RecommendationLine); })
                    .ColorAndOpacity(FLinearColor(1.0f, 0.75f, 0.3f))
                    .AutoWrapText(true)
                ]
                + SScrollBox::Slot().Padding(0, 0, 0, 4)
                [
                    SNew(SHorizontalBox)
                    + SHorizontalBox::Slot().AutoWidth()
                    [
                        SNew(SButton)
                        .Text(LOCTEXT("TestModel", "Étalonner le modèle (optionnel)"))
                        .ToolTipText(LOCTEXT("TestModelTip", "Charge le modèle et lui fait passer trois petits tests d'agent (format, choix d'outil, réponse) : vitesse et fiabilité mesurées, gardées pour ce modèle. Le premier chargement peut prendre plusieurs minutes."))
                        .IsEnabled_Lambda([this]() { return Orchestrator.IsValid() && TestTaskId.IsEmpty() && SelectedModel.IsValid() && !SelectedModel->Path.IsEmpty(); })
                        .OnClicked(this, &SUEAssistWizard::OnTestModel)
                    ]
                    + SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center).Padding(8, 0, 0, 0)[ Note([this]() { return TestLine; }) ]
                ]
                + SScrollBox::Slot().Padding(0, 0, 0, 12)[ SNew(SBox) ]

                // 3. Rules.
                + SScrollBox::Slot().Padding(0, 0, 0, 4)[ Heading(LOCTEXT("Step3", "3. Règles du projet (partagées avec l'équipe)")) ]
                + SScrollBox::Slot().Padding(0, 0, 0, 4)
                [
                    PresetBox(EUEAssistRulePreset::Prudent, LOCTEXT("Prudent", "Prudent"),
                        LOCTEXT("PrudentDesc", "Tout est confirmé. Pas de suppression, pas de script Python, pas de code C++. Idéal pour découvrir."))
                ]
                + SScrollBox::Slot().Padding(0, 0, 0, 4)
                [
                    PresetBox(EUEAssistRulePreset::Standard, LOCTEXT("Standard", "Standard (recommandé)"),
                        LOCTEXT("StandardDesc", "Plans, scripts et code sont proposés puis appliqués après ta validation. Copies de sauvegarde automatiques."))
                ]
                + SScrollBox::Slot().Padding(0, 0, 0, 8)
                [
                    PresetBox(EUEAssistRulePreset::Libre, LOCTEXT("Libre", "Libre"),
                        LOCTEXT("LibreDesc", "Moins de confirmations : les corrections automatiques s'enchaînent sans redemander. Les suppressions restent confirmées."))
                ]
                + SScrollBox::Slot().Padding(0, 0, 0, 4)
                [
                    SNew(SHorizontalBox)
                    + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 6, 0)[ SNew(STextBlock).Text(LOCTEXT("Root", "Dossier où l'IA peut écrire")) ]
                    + SHorizontalBox::Slot().FillWidth(1.0f)
                    [
                        SAssignNew(RootBox, SEditableTextBox).Text(FText::FromString(Rules->GetPrimaryRoot().IsEmpty() ? FString(TEXT("/Game/UEAssist/AI_Sandbox")) : Rules->GetPrimaryRoot()))
                    ]
                ]
                + SScrollBox::Slot().Padding(0, 0, 0, 4)
                [
                    SNew(SCheckBox)
                    .IsChecked_Lambda([this]() { return bAllowOnline ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
                    .OnCheckStateChanged_Lambda([this](ECheckBoxState State) { bAllowOnline = State == ECheckBoxState::Checked; })
                    [
                        SNew(STextBlock)
                        .Text(LOCTEXT("Online", "Autoriser les fournisseurs en ligne (Anthropic, OpenAI, Seedance, Meshy). Décoché : rien ne quitte la machine."))
                        .AutoWrapText(true)
                    ]
                ]
            ]

            + SVerticalBox::Slot().AutoHeight().Padding(0, 10, 0, 0).HAlign(HAlign_Right)
            [
                SNew(SHorizontalBox)
                + SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
                [
                    SNew(SButton).Text(LOCTEXT("Later", "Plus tard")).OnClicked(this, &SUEAssistWizard::OnLater)
                ]
                + SHorizontalBox::Slot().AutoWidth()
                [
                    SNew(SButton).Text(LOCTEXT("Finish", "Terminer")).OnClicked(this, &SUEAssistWizard::OnFinish)
                ]
            ]
        ]
    ];

    DetectHardware();
    const FString CustomExe = Settings->LlamaServerPath.FilePath.TrimStartAndEnd();
    if (!CustomExe.IsEmpty() && FPaths::FileExists(CustomExe))
    {
        ServerLine = TEXT("llama-server personnalisé : il remplace le llama.cpp intégré au plugin. Vide le champ pour revenir au llama.cpp intégré.");
    }
    else if (!UEAssist::LlamaBuilds::GetCandidates(FString()).IsEmpty())
    {
        // A custom path that is only temporarily missing (unplugged drive) is kept: the bundled build covers meanwhile.
        ServerLine = BundledServerLine();
        if (!CustomExe.IsEmpty())
        {
            ServerLine = FString::Printf(TEXT("llama-server personnalisé introuvable pour l'instant (« %s ») : le llama.cpp intégré prend le relais. Vide le champ pour l'oublier. "), *CustomExe) + ServerLine;
        }
    }
    else
    {
        DetectServer();
    }
    if (Settings->ModelsRootPath.Path.IsEmpty())
    {
        const TArray<FString> Folders = FindModelFolderCandidates();
        if (Folders.Num() > 0)
        {
            ModelsDirBox->SetText(FText::FromString(Folders[0]));
        }
    }
    ScanModels();
}

void SUEAssistWizard::DetectHardware()
{
    GpuTotalMiB = 0;
    GpuFreeMiB = -1;
    FString GpuText = TEXT("aucun GPU NVIDIA détecté (le build Vulkan utilisera une autre carte graphique s'il en trouve une, sinon le CPU, plus lent)");
#if PLATFORM_WINDOWS
    const FString Smi = FPaths::Combine(FPlatformMisc::GetEnvironmentVariable(TEXT("SystemRoot")), TEXT("System32"), TEXT("nvidia-smi.exe"));
    int32 ReturnCode = -1;
    FString Out;
    FString Err;
    if (FPaths::FileExists(Smi) && FPlatformProcess::ExecProcess(*Smi, TEXT("--query-gpu=name,memory.total,memory.free --format=csv,noheader,nounits"), &ReturnCode, &Out, &Err) && ReturnCode == 0)
    {
        const TArray<FUEAssistDeviceInfo> Devices = UEAssist::Tuning::ParseNvidiaSmi(Out);
        if (Devices.Num() > 0)
        {
            GpuTotalMiB = Devices[0].TotalMiB;
            GpuFreeMiB = Devices[0].FreeMiB;
            GpuText = FString::Printf(TEXT("%s, %.1f Go de VRAM (%.1f Go libres maintenant)"), *Devices[0].Description, GpuTotalMiB / 1024.0, GpuFreeMiB / 1024.0);
        }
    }
#endif
    const FPlatformMemoryConstants& Memory = FPlatformMemory::GetConstants();
    Profile = RecommendProfile(GpuTotalMiB);
    HardwareLine = FString::Printf(TEXT("GPU : %s. RAM : %u Go. CPU : %d coeurs physiques. Profil conseillé : %s."),
        *GpuText, Memory.TotalPhysicalGB, FPlatformMisc::NumberOfCores(),
        Profile == EUEAssistPerformanceProfile::Fast ? TEXT("Rapide") : (Profile == EUEAssistPerformanceProfile::Balanced ? TEXT("Équilibré") : TEXT("Qualité")));
}

void SUEAssistWizard::DetectServer()
{
    const TArray<FString> Candidates = FindLlamaServerCandidates();
    if (Candidates.IsEmpty())
    {
        if (UEAssist::LlamaBuilds::GetCandidates(FString()).IsEmpty())
        {
            ServerLine = TEXT("llama-server.exe introuvable. Installe llama.cpp (build CUDA pour un GPU NVIDIA) puis indique le chemin ci-dessus.");
        }
        else
        {
            ServerLine = TEXT("Aucune autre installation de llama.cpp sur ce PC. ") + BundledServerLine();
        }
        return;
    }
    ServerPathBox->SetText(FText::FromString(Candidates[0]));
    ServerLine = Candidates.Num() == 1 ? TEXT("Trouvé : ") + Candidates[0]
        : FString::Printf(TEXT("Trouvé : %s (%d autres emplacements : %s)"), *Candidates[0], Candidates.Num() - 1, *FString::Join(TArray<FString>(Candidates.GetData() + 1, Candidates.Num() - 1), TEXT(", ")));
}

SUEAssistWizard::FModelRowPtr SUEAssistWizard::MakeModelRow(const FString& File) const
{
    const UUEAssistSettings* Settings = GetDefault<UUEAssistSettings>();
    FModelRowPtr Row = MakeShared<FModelRow>();
    Row->Path = FPaths::ConvertRelativePathToFull(File);
    Row->SizeGB = IFileManager::Get().FileSize(*File) / (1024.0 * 1024.0 * 1024.0);

    FString Estimate = TEXT("en-tête GGUF illisible");
    FUEAssistTuningInput Input;
    Input.Model = UEAssist::Gguf::ReadInfo(File);
    if (Input.Model.bValid)
    {
        Input.bDevicesProbed = GpuFreeMiB >= 0;
        Input.bHasGpu = GpuTotalMiB > 0;
        Input.Gpu.TotalMiB = GpuTotalMiB;
        // Unreal will be running next to the model: estimate with today's free VRAM.
        Input.Gpu.FreeMiB = FMath::Max<int64>(0, GpuFreeMiB);
        Input.Profile = Profile;
        Input.MarginGB = Settings->UnrealVramMarginGB;
        Input.PhysicalCores = FPlatformMisc::NumberOfCores();
        Input.FreeRamMiB = static_cast<int64>(FPlatformMemory::GetStats().AvailablePhysical / (1024 * 1024));
        const FUEAssistTuning Tuning = UEAssist::Tuning::Compute(Input);
        Row->GpuLayers = Tuning.EstimatedGpuLayers;
        Row->TotalLayers = Tuning.TotalLayers > 0 ? Tuning.TotalLayers : Input.Model.BlockCount;
        Row->bFullyOnGpu = Row->TotalLayers > 0 && Row->GpuLayers >= Row->TotalLayers;
        if (!Input.bHasGpu)
        {
            Estimate = TEXT("CPU");
        }
        else if (Row->bFullyOnGpu)
        {
            Estimate = TEXT("tient entièrement dans la VRAM");
        }
        else if (Row->GpuLayers > 0)
        {
            Estimate = FString::Printf(TEXT("%d/%d couches sur le GPU, reste sur le CPU"), Row->GpuLayers, Row->TotalLayers);
        }
        else
        {
            Estimate = TEXT("trop gros pour la VRAM libre : CPU (lent)");
        }
        if (Tuning.EstimatedTokensPerSecond > 0.0)
        {
            Estimate += FString::Printf(TEXT(", ~%.1f tok/s"), Tuning.EstimatedTokensPerSecond);
        }
        if (Tuning.DiskMiB > 256.0)
        {
            Estimate += TEXT(", lit en partie depuis le disque (très lent)");
        }
    }
    Row->Label = FString::Printf(TEXT("%s  (%.1f Go, %s)"), *FPaths::GetCleanFilename(File), Row->SizeGB, *Estimate);
    return Row;
}

void SUEAssistWizard::ScanModels()
{
    ModelRows.Reset();
    SelectedModel.Reset();
    RecommendationLine.Reset();
    const FString Dir = ModelsDirBox.IsValid() ? ModelsDirBox->GetText().ToString().TrimStartAndEnd() : FString();
    TArray<FString> Files;
    if (!Dir.IsEmpty() && IFileManager::Get().DirectoryExists(*Dir))
    {
        IFileManager::Get().FindFilesRecursive(Files, *Dir, TEXT("*.gguf"), true, false);
    }

    const UUEAssistSettings* Settings = GetDefault<UUEAssistSettings>();
    for (const FString& File : Files)
    {
        if (FPaths::GetCleanFilename(File).Contains(TEXT("mmproj"), ESearchCase::IgnoreCase))
        {
            continue;
        }
        ModelRows.Add(MakeModelRow(File));
    }
    // The model already chosen may be anywhere: keep it in the list so that Terminer does not replace it.
    const FString Current = FPaths::ConvertRelativePathToFull(Settings->GetMainModel());
    if (!Settings->GetMainModel().IsEmpty() && FPaths::FileExists(Current)
        && !ModelRows.ContainsByPredicate([&Current](const FModelRowPtr& Row) { return Row->Path.Equals(Current, ESearchCase::IgnoreCase); }))
    {
        ModelRows.Add(MakeModelRow(Current));
    }
    ModelRows.Sort([](const FModelRowPtr& A, const FModelRowPtr& B) { return A->SizeGB < B->SizeGB; });

    if (ModelRows.IsEmpty())
    {
        ModelsLine = Dir.IsEmpty() ? TEXT("Indique le dossier qui contient tes modèles .gguf.") : TEXT("Aucun fichier .gguf dans ce dossier.");
    }
    else
    {
        ModelsLine = FString::Printf(TEXT("%d modèle(s) trouvé(s). Estimation avec la VRAM libre actuelle (Unreal compris)."), ModelRows.Num());
        const int32 Recommended = PickRecommended(ModelRows);
        int32 Selected = ModelRows.IndexOfByPredicate([&Current](const FModelRowPtr& Row) { return Row->Path.Equals(Current, ESearchCase::IgnoreCase); });
        if (Selected == INDEX_NONE)
        {
            Selected = Recommended;
        }
        if (ModelRows.IsValidIndex(Selected))
        {
            SelectedModel = ModelRows[Selected];
        }
        if (ModelRows.IsValidIndex(Recommended))
        {
            RecommendationLine = FString::Printf(TEXT("Conseil : %s%s"), *FPaths::GetBaseFilename(ModelRows[Recommended]->Path),
                ModelRows[Recommended]->bFullyOnGpu ? TEXT(" (le plus gros modèle qui tient dans la VRAM : bon équilibre vitesse/qualité).")
                : TEXT(". Aucun modèle ne tient entièrement dans la VRAM : un modèle de 3 à 4 milliards de paramètres (Q4/Q5) serait bien plus rapide."));
        }
    }
    if (ModelCombo.IsValid())
    {
        ModelCombo->RefreshOptions();
        ModelCombo->SetSelectedItem(SelectedModel);
    }
}

FReply SUEAssistWizard::OnPickModel()
{
    const FString StartDir = SelectedModel.IsValid() ? FPaths::GetPath(SelectedModel->Path) : ModelsDirBox->GetText().ToString().TrimStartAndEnd();
    FString File;
    if (!BrowseForModel(SharedThis(this), StartDir, File))
    {
        return FReply::Handled();
    }
    const FModelRowPtr* Known = ModelRows.FindByPredicate([&File](const FModelRowPtr& Row) { return Row->Path.Equals(File, ESearchCase::IgnoreCase); });
    if (Known)
    {
        SelectedModel = *Known;
    }
    else
    {
        SelectedModel = MakeModelRow(File);
        ModelRows.Add(SelectedModel);
    }
    ModelsLine = TEXT("Modèle choisi : ") + File;
    if (ModelCombo.IsValid())
    {
        ModelCombo->RefreshOptions();
        ModelCombo->SetSelectedItem(SelectedModel);
    }
    return FReply::Handled();
}

FReply SUEAssistWizard::OnTestModel()
{
    if (!Orchestrator.IsValid() || !SelectedModel.IsValid())
    {
        return FReply::Handled();
    }
    UUEAssistSettings* Settings = GetMutableDefault<UUEAssistSettings>();
    Settings->LlamaServerPath.FilePath = ServerPathBox->GetText().ToString().TrimStartAndEnd();
    Settings->MainModelPath.FilePath = SelectedModel->Path;
    Settings->PerformanceProfile = Profile;
    Settings->SaveConfig();

    if (Orchestrator->IsBusy())
    {
        TestLine = TEXT("Une tâche utilise le modèle : attends sa fin pour étalonner.");
        return FReply::Handled();
    }
    const FUEAssistEditorModule& Module = FModuleManager::GetModuleChecked<FUEAssistEditorModule>(TEXT("UEAssistEditor"));
    const TSharedPtr<IUEAssistProvider> Provider = Module.GetServices().Providers.IsValid() ? Module.GetServices().Providers->Find(TEXT("local-director")) : nullptr;
    if (!Provider.IsValid())
    {
        TestLine = TEXT("Modèle local indisponible.");
        return FReply::Handled();
    }
    // Calibration: three agent probes on the real model; the profile is kept for this model on this PC.
    TestTaskId = TEXT("calibration");
    TestLine = TEXT("Étalonnage : chargement du modèle...");
    Calibrator = MakeShared<FUEAssistModelCalibrator>();
    TWeakPtr<SUEAssistWizard> WeakThis = SharedThis(this);
    Calibrator->Run(Provider.ToSharedRef(), SelectedModel->Path,
        [WeakThis](const FString& Status)
        {
            if (const TSharedPtr<SUEAssistWizard> Self = WeakThis.Pin())
            {
                Self->TestLine = Status;
            }
        },
        [WeakThis](const FUEAssistModelProfile& Result, const FString& Error)
        {
            if (const TSharedPtr<SUEAssistWizard> Self = WeakThis.Pin())
            {
                Self->TestTaskId.Reset();
                if (!Error.IsEmpty())
                {
                    Self->TestLine = TEXT("Échec : ") + Error.Left(300);
                    return;
                }
                const double Reliability = Result.AgentReliability();
                Self->TestLine = FString::Printf(TEXT("%s. %s"), *Result.Describe(),
                    Reliability >= 0.6 ? TEXT("Bon choix pour l'agent.")
                    : (Reliability >= 0.35 ? TEXT("Utilisable, mais vérifie ses propositions ; un modèle plus gros serait plus fiable.")
                    : TEXT("Peu fiable pour l'agent : garde-le pour le chat, ou prends un modèle plus gros / le moteur en ligne.")));
            }
        });
    return FReply::Handled();
}

FReply SUEAssistWizard::OnFinish()
{
    UUEAssistSettings* Settings = GetMutableDefault<UUEAssistSettings>();
    // Empty: the llama.cpp shipped with the plugin.
    Settings->LlamaServerPath.FilePath = ServerPathBox->GetText().ToString().TrimStartAndEnd();
    const FString ModelsDir = ModelsDirBox->GetText().ToString().TrimStartAndEnd();
    if (!ModelsDir.IsEmpty())
    {
        Settings->ModelsRootPath.Path = ModelsDir;
    }
    if (SelectedModel.IsValid() && !SelectedModel->Path.IsEmpty())
    {
        Settings->MainModelPath.FilePath = SelectedModel->Path;
        Settings->RememberModel(SelectedModel->Path);
    }
    Settings->PerformanceProfile = Profile;
    Settings->bFirstRunWizardDone = true;
    Settings->SaveConfig();

    UUEAssistProjectSettings* Rules = GetMutableDefault<UUEAssistProjectSettings>();
    Rules->ApplyPreset(Preset);
    Rules->bAllowOnlineProviders = bAllowOnline;
    const FString Root = RootBox->GetText().ToString().TrimStartAndEnd();
    if (!Root.IsEmpty())
    {
        Rules->AllowedContentRoots.Remove(Root);
        Rules->AllowedContentRoots.Insert(Root, 0);
    }
    Rules->TryUpdateDefaultConfigFile();
    CloseWindow();
    return FReply::Handled();
}

FReply SUEAssistWizard::OnLater()
{
    // Not asked again automatically; the panel keeps an "Assistant" button.
    UUEAssistSettings* Settings = GetMutableDefault<UUEAssistSettings>();
    Settings->bFirstRunWizardDone = true;
    Settings->SaveConfig();
    CloseWindow();
    return FReply::Handled();
}

void SUEAssistWizard::CloseWindow()
{
    if (const TSharedPtr<SWindow> Pinned = Window.Pin())
    {
        Pinned->RequestDestroyWindow();
    }
}

void SUEAssistWizard::RunToolScript(const FString& Script, const FString& Arguments, bool bStopLocalModel)
{
    if (!UEAssist::Confirm(LOCTEXT("DownloadTitle", "Téléchargement"),
        FText::Format(LOCTEXT("DownloadBody", "Lancer {0} ?\nLe script télécharge les fichiers officiels depuis GitHub (empreintes SHA-256 vérifiées) dans le dossier ThirdParty du plugin."), FText::FromString(Script))))
    {
        return;
    }
    if (bStopLocalModel)
    {
        // Windows cannot replace DLLs in use: llama-server must be stopped first.
        const FUEAssistEditorModule& Module = FModuleManager::GetModuleChecked<FUEAssistEditorModule>(TEXT("UEAssistEditor"));
        if (Module.GetServices().LocalServer.IsValid())
        {
            Module.GetServices().LocalServer->Stop(TEXT("Mise à jour de llama.cpp."));
        }
    }
    FString Error;
    ServerLine = UEAssist::Process::LaunchToolScript(Script, Arguments, Error)
        ? FString::Printf(TEXT("%s lancé dans une fenêtre PowerShell. Une fois terminé, le nouveau moteur est utilisé au prochain chargement."), *Script)
        : Error;
}

#undef LOCTEXT_NAMESPACE
