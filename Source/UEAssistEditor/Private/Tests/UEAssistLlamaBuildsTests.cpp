#include "AI/UEAssistLlamaBuilds.h"
#include "UEAssistSettings.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
    constexpr EAutomationTestFlags LlamaBuildsTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter;

    FUEAssistDeviceInfo MakeDevice(const TCHAR* Name, const TCHAR* Description, int64 FreeMiB)
    {
        FUEAssistDeviceInfo Device;
        Device.Name = Name;
        Device.Description = Description;
        Device.TotalMiB = FreeMiB + 512;
        Device.FreeMiB = FreeMiB;
        return Device;
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistLlamaGpuTest, "UEAssist.LlamaBuilds.PickGpu", LlamaBuildsTestFlags)
bool FUEAssistLlamaGpuTest::RunTest(const FString& Parameters)
{
    using namespace UEAssist::LlamaBuilds;
    TestTrue(TEXT("Intel UHD is integrated"), LooksIntegratedGpu(TEXT("Intel(R) UHD Graphics")));
    TestTrue(TEXT("Intel Iris Xe is integrated"), LooksIntegratedGpu(TEXT("Intel(R) Iris(R) Xe Graphics")));
    TestTrue(TEXT("Intel Arc without model number is integrated"), LooksIntegratedGpu(TEXT("Intel(R) Arc(TM) Graphics")));
    TestFalse(TEXT("Intel Arc A770 is dedicated"), LooksIntegratedGpu(TEXT("Intel(R) Arc(TM) A770 Graphics")));
    TestTrue(TEXT("AMD APU is integrated"), LooksIntegratedGpu(TEXT("AMD Radeon(TM) Graphics")));
    TestTrue(TEXT("AMD 780M is integrated"), LooksIntegratedGpu(TEXT("AMD Radeon 780M Graphics")));
    TestFalse(TEXT("AMD RX is dedicated"), LooksIntegratedGpu(TEXT("AMD Radeon RX 7800 XT")));
    TestFalse(TEXT("NVIDIA is dedicated"), LooksIntegratedGpu(TEXT("NVIDIA GeForce RTX 3050 6GB Laptop GPU")));

    // Reference laptop, Vulkan build: the Intel iGPU reports more free memory (shared RAM) than the RTX.
    TArray<FUEAssistDeviceInfo> Devices = {
        MakeDevice(TEXT("Vulkan0"), TEXT("NVIDIA GeForce RTX 3050 6GB Laptop GPU"), 5233),
        MakeDevice(TEXT("Vulkan1"), TEXT("Intel(R) UHD Graphics"), 7346) };
    TestEqual(TEXT("Dedicated GPU before the integrated one"), PickGpu(Devices), 0);
    Devices.Swap(0, 1);
    TestEqual(TEXT("Order does not matter"), PickGpu(Devices), 1);

    Devices = { MakeDevice(TEXT("Vulkan0"), TEXT("Intel(R) UHD Graphics"), 7346) };
    TestEqual(TEXT("An integrated GPU alone is used"), PickGpu(Devices), 0);

    Devices = { MakeDevice(TEXT("CUDA0"), TEXT("NVIDIA GeForce RTX 3060"), 3000), MakeDevice(TEXT("CUDA1"), TEXT("NVIDIA GeForce RTX 4090"), 20000) };
    TestEqual(TEXT("Among dedicated GPUs, the most free VRAM"), PickGpu(Devices), 1);

    TestEqual(TEXT("No device"), PickGpu(TArray<FUEAssistDeviceInfo>()), static_cast<int32>(INDEX_NONE));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistLlamaCandidatesTest, "UEAssist.LlamaBuilds.Candidates", LlamaBuildsTestFlags)
bool FUEAssistLlamaCandidatesTest::RunTest(const FString& Parameters)
{
    using namespace UEAssist::LlamaBuilds;
    const FString Root = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("UE_ASSIST"), TEXT("tests"), TEXT("llama_builds")));
    IFileManager::Get().DeleteDirectory(*Root, false, true);
    auto Touch = [](const FString& Path) { return FFileHelper::SaveStringToFile(TEXT("test"), *Path); };
    const FString CudaExe = FPaths::Combine(Root, TEXT("win64-cuda"), TEXT("llama-server.exe"));
    const FString VulkanExe = FPaths::Combine(Root, TEXT("win64-vulkan"), TEXT("llama-server.exe"));
    const FString CustomExe = FPaths::Combine(Root, TEXT("custom"), TEXT("llama-server.exe"));
    TestTrue(TEXT("Fake builds written"), Touch(CudaExe) && Touch(VulkanExe) && Touch(CustomExe));

    TArray<FUEAssistLlamaCandidate> Candidates = GetCandidates(FString(), Root);
    if (TestEqual(TEXT("Both shipped builds"), Candidates.Num(), 2))
    {
        TestTrue(TEXT("CUDA first"), Candidates[0].Build == EUEAssistLlamaBuild::Cuda && Candidates[0].ExePath == CudaExe);
        TestTrue(TEXT("Vulkan second"), Candidates[1].Build == EUEAssistLlamaBuild::Vulkan && Candidates[1].ExePath == VulkanExe);
    }

    Candidates = GetCandidates(CustomExe, Root);
    if (TestEqual(TEXT("A custom llama-server replaces the shipped builds"), Candidates.Num(), 1))
    {
        TestTrue(TEXT("Custom build"), Candidates[0].Build == EUEAssistLlamaBuild::Custom && Candidates[0].ExePath == CustomExe);
    }

    // The custom executable was on a drive that is no longer there: the shipped builds take over.
    Candidates = GetCandidates(TEXT("Z:/UE_ASSIST_absent/llama-server.exe"), Root);
    TestTrue(TEXT("Missing custom path falls back to the shipped builds"), Candidates.Num() == 2 && Candidates[0].Build == EUEAssistLlamaBuild::Cuda);

    IFileManager::Get().Delete(*CudaExe);
    Candidates = GetCandidates(FString(), Root);
    TestTrue(TEXT("Vulkan alone"), Candidates.Num() == 1 && Candidates[0].Build == EUEAssistLlamaBuild::Vulkan);
    TestEqual(TEXT("Nothing shipped, nothing set"), GetCandidates(FString(), FPaths::Combine(Root, TEXT("absent"))).Num(), 0);
    IFileManager::Get().DeleteDirectory(*Root, false, true);

    // Both builds installed in the plugin by Tools/Get-LlamaCpp.ps1.
    const TArray<FUEAssistLlamaCandidate> Shipped = GetCandidates(FString());
    AddInfo(TEXT("llama.cpp intégré : ") + GetBundledRoot());
    TestEqual(TEXT("CUDA and Vulkan builds installed (Tools/Get-LlamaCpp.ps1)"), Shipped.Num(), 2);
    return true;
}

// Models picked anywhere with "Parcourir..." stay listed in the panel: most recent first, no duplicates, 10 at most.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistRecentModelsTest, "UEAssist.Settings.RecentModels", LlamaBuildsTestFlags)
bool FUEAssistRecentModelsTest::RunTest(const FString& Parameters)
{
    UUEAssistSettings* Settings = NewObject<UUEAssistSettings>();
    Settings->RecentModelPaths.Reset();
    Settings->RememberModel(TEXT("D:/Modeles/a.gguf"));
    Settings->RememberModel(TEXT("E:/Autre/b.gguf"));
    Settings->RememberModel(TEXT("d:/modeles/A.gguf"));
    if (TestEqual(TEXT("No duplicate (case-insensitive)"), Settings->RecentModelPaths.Num(), 2))
    {
        TestTrue(TEXT("Most recent first"), Settings->RecentModelPaths[0].Equals(TEXT("D:/Modeles/a.gguf"), ESearchCase::IgnoreCase));
    }
    for (int32 Index = 0; Index < 12; ++Index)
    {
        Settings->RememberModel(FString::Printf(TEXT("F:/M/model%d.gguf"), Index));
    }
    TestEqual(TEXT("At most 10 models"), Settings->RecentModelPaths.Num(), 10);
    TestTrue(TEXT("Newest kept"), Settings->RecentModelPaths[0].EndsWith(TEXT("model11.gguf")));
    Settings->RememberModel(TEXT("   "));
    TestEqual(TEXT("Blank path ignored"), Settings->RecentModelPaths.Num(), 10);
    return true;
}

#endif
