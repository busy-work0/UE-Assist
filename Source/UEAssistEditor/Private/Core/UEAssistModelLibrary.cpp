#include "Core/UEAssistModelLibrary.h"

#include "AI/UEAssistLlamaBuilds.h"
#include "Core/UEAssistGguf.h"
#include "Core/UEAssistJson.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "Serialization/Archive.h"
#include "UEAssistSettings.h"

namespace UEAssist::ModelLibrary
{
    namespace
    {
        constexpr int64 MaxSafetensorsHeader = 64ll * 1024 * 1024;

        bool HasRoot(const TArray<FString>& Roots, const TCHAR* Root)
        {
            return Roots.ContainsByPredicate([Root](const FString& Value) { return Value.Equals(Root, ESearchCase::IgnoreCase); });
        }

        bool HasRootPrefix(const TArray<FString>& Roots, const TCHAR* Prefix)
        {
            return Roots.ContainsByPredicate([Prefix](const FString& Value) { return Value.StartsWith(Prefix, ESearchCase::IgnoreCase); });
        }

        // Largest file of a kind: when a folder holds several, the full-precision or main one is usually the biggest.
        FString Largest(const TArray<FUEAssistModelFile>& Files, EUEAssistModelFileKind Kind)
        {
            const FUEAssistModelFile* Best = nullptr;
            for (const FUEAssistModelFile& File : Files)
            {
                if (File.Kind == Kind && (!Best || File.Bytes > Best->Bytes))
                {
                    Best = &File;
                }
            }
            return Best ? Best->Path : FString();
        }
    }

    const TCHAR* KindLabel(EUEAssistModelFileKind Kind)
    {
        switch (Kind)
        {
        case EUEAssistModelFileKind::TextModel: return TEXT("modèle de texte");
        case EUEAssistModelFileKind::VisionProjector: return TEXT("projecteur vision");
        case EUEAssistModelFileKind::ImageCheckpoint: return TEXT("modèle image complet");
        case EUEAssistModelFileKind::DiffusionModel: return TEXT("modèle de diffusion");
        case EUEAssistModelFileKind::Vae: return TEXT("VAE");
        case EUEAssistModelFileKind::ClipTextEncoder: return TEXT("encodeur CLIP");
        case EUEAssistModelFileKind::T5TextEncoder: return TEXT("encodeur T5");
        case EUEAssistModelFileKind::LlmTextEncoder: return TEXT("encodeur LLM");
        default: return TEXT("inconnu");
        }
    }

    EUEAssistModelFileKind ClassifyRoots(const TArray<FString>& Roots, const FString& Architecture, bool bHasLayers)
    {
        const FString Arch = Architecture.ToLower();
        // Vision projectors: CLIP architecture in GGUF, or vision tower + projector tensors without language layers.
        if (Arch == TEXT("clip") || ((HasRoot(Roots, TEXT("v.blk")) || HasRootPrefix(Roots, TEXT("mm"))) && !HasRoot(Roots, TEXT("blk"))))
        {
            return EUEAssistModelFileKind::VisionProjector;
        }
        if (Arch.StartsWith(TEXT("t5")) || (HasRoot(Roots, TEXT("encoder")) && HasRoot(Roots, TEXT("shared"))) || HasRoot(Roots, TEXT("enc")))
        {
            return EUEAssistModelFileKind::T5TextEncoder;
        }
        if (!Arch.IsEmpty() && bHasLayers && HasRoot(Roots, TEXT("blk")))
        {
            return EUEAssistModelFileKind::TextModel;
        }
        const bool bDiffusion = HasRoot(Roots, TEXT("model.diffusion_model"));
        const bool bVaeInside = HasRoot(Roots, TEXT("first_stage_model"));
        if (bDiffusion && bVaeInside)
        {
            return EUEAssistModelFileKind::ImageCheckpoint;
        }
        if (bDiffusion || HasRoot(Roots, TEXT("double_blocks")) || HasRoot(Roots, TEXT("single_blocks")) || HasRoot(Roots, TEXT("joint_blocks"))
            || HasRoot(Roots, TEXT("transformer_blocks")) || HasRoot(Roots, TEXT("noise_refiner")) || HasRoot(Roots, TEXT("context_refiner")))
        {
            return EUEAssistModelFileKind::DiffusionModel;
        }
        if (bVaeInside || (HasRoot(Roots, TEXT("decoder")) && HasRoot(Roots, TEXT("encoder"))) || (HasRoot(Roots, TEXT("decoder")) && HasRoot(Roots, TEXT("post_quant_conv"))))
        {
            return EUEAssistModelFileKind::Vae;
        }
        if (HasRoot(Roots, TEXT("text_model")) || HasRoot(Roots, TEXT("text_projection")) || HasRootPrefix(Roots, TEXT("cond_stage_model")))
        {
            return EUEAssistModelFileKind::ClipTextEncoder;
        }
        if (HasRoot(Roots, TEXT("model.layers")) || HasRoot(Roots, TEXT("lm_head")) || HasRoot(Roots, TEXT("model.embed_tokens")))
        {
            return EUEAssistModelFileKind::LlmTextEncoder;
        }
        return EUEAssistModelFileKind::Unknown;
    }

    bool ReadSafetensorsNames(const FString& Path, TArray<FString>& OutNames)
    {
        OutNames.Reset();
        TUniquePtr<FArchive> Reader(IFileManager::Get().CreateFileReader(*Path));
        if (!Reader || Reader->TotalSize() < 8)
        {
            return false;
        }
        uint64 HeaderLength = 0;
        Reader->Serialize(&HeaderLength, sizeof(HeaderLength));
        if (HeaderLength == 0 || HeaderLength > static_cast<uint64>(FMath::Min<int64>(MaxSafetensorsHeader, Reader->TotalSize() - 8)))
        {
            return false;
        }
        TArray<uint8> Bytes;
        Bytes.SetNumUninitialized(static_cast<int32>(HeaderLength) + 1);
        Reader->Serialize(Bytes.GetData(), static_cast<int64>(HeaderLength));
        Bytes[static_cast<int32>(HeaderLength)] = 0;
        const TSharedPtr<FJsonObject> Header = UEAssist::Json::Parse(UTF8_TO_TCHAR(reinterpret_cast<const ANSICHAR*>(Bytes.GetData())));
        if (!Header.IsValid())
        {
            return false;
        }
        for (const auto& Pair : Header->Values)
        {
            const FString Name(Pair.Key);
            if (Name != TEXT("__metadata__"))
            {
                OutNames.Add(Name);
            }
        }
        return OutNames.Num() > 0;
    }

    FUEAssistModelFile ClassifyFile(const FString& Path)
    {
        FUEAssistModelFile File;
        File.Path = FPaths::ConvertRelativePathToFull(Path);
        File.Bytes = IFileManager::Get().FileSize(*Path);
        const FString Extension = FPaths::GetExtension(Path).ToLower();
        TArray<FString> Roots;
        if (Extension == TEXT("gguf"))
        {
            const FUEAssistGgufInfo Info = UEAssist::Gguf::ReadInfo(Path);
            Roots = Info.TensorRoots;
            File.Kind = ClassifyRoots(Roots, Info.Architecture, Info.BlockCount > 0);
            // Older projector files may carry no CLIP architecture key: the file name settles it.
            if (File.Kind == EUEAssistModelFileKind::Unknown && UEAssist::LlamaBuilds::IsProjectorFile(Path))
            {
                File.Kind = EUEAssistModelFileKind::VisionProjector;
            }
        }
        else if (Extension == TEXT("safetensors"))
        {
            TArray<FString> Names;
            if (ReadSafetensorsNames(Path, Names))
            {
                for (const FString& Name : Names)
                {
                    Roots.AddUnique(UEAssist::Gguf::TensorRoot(Name));
                }
            }
            File.Kind = ClassifyRoots(Roots, FString(), false);
        }
        else if (Extension == TEXT("ckpt"))
        {
            // Pickled checkpoints cannot be read safely: by convention they are complete SD checkpoints.
            File.Kind = EUEAssistModelFileKind::ImageCheckpoint;
        }
        File.bSdxl = File.Kind == EUEAssistModelFileKind::ImageCheckpoint && HasRootPrefix(Roots, TEXT("conditioner"));
        return File;
    }

    FUEAssistModelImport Group(const TArray<FUEAssistModelFile>& Files)
    {
        FUEAssistModelImport Import;
        TArray<FString> Projectors;
        for (const FUEAssistModelFile& File : Files)
        {
            if (File.Kind == EUEAssistModelFileKind::VisionProjector)
            {
                Projectors.Add(File.Path);
            }
            else if (File.Kind == EUEAssistModelFileKind::Unknown)
            {
                Import.Unknown.Add(File.Path);
            }
        }
        for (const FUEAssistModelFile& File : Files)
        {
            if (File.Kind != EUEAssistModelFileKind::TextModel)
            {
                continue;
            }
            // Projectors of the same folder, matched by name (same rule as the automatic lookup at load time).
            TArray<FString> SameFolder = Projectors.FilterByPredicate([&File](const FString& Projector)
            {
                return FPaths::GetPath(Projector).Equals(FPaths::GetPath(File.Path), ESearchCase::IgnoreCase);
            });
            FUEAssistModelImport::FTextModel Text;
            Text.Model = File.Path;
            Text.Projector = UEAssist::LlamaBuilds::PickProjector(File.Path, SameFolder);
            Import.TextModels.Add(Text);
        }
        Import.ImageCheckpoint = Largest(Files, EUEAssistModelFileKind::ImageCheckpoint);
        if (!Import.ImageCheckpoint.IsEmpty())
        {
            Import.bSdxl = Files.ContainsByPredicate([&Import](const FUEAssistModelFile& File) { return File.Path == Import.ImageCheckpoint && File.bSdxl; });
        }
        else
        {
            Import.DiffusionModel = Largest(Files, EUEAssistModelFileKind::DiffusionModel);
            Import.Vae = Largest(Files, EUEAssistModelFileKind::Vae);
            Import.ClipL = Largest(Files, EUEAssistModelFileKind::ClipTextEncoder);
            Import.T5 = Largest(Files, EUEAssistModelFileKind::T5TextEncoder);
            Import.Llm = Largest(Files, EUEAssistModelFileKind::LlmTextEncoder);
        }
        return Import;
    }

    FUEAssistModelImport ScanFolder(const FString& Folder, int32 MaxFiles)
    {
        TArray<FString> Paths;
        for (const TCHAR* Pattern : { TEXT("*.gguf"), TEXT("*.safetensors"), TEXT("*.ckpt") })
        {
            TArray<FString> Found;
            IFileManager::Get().FindFilesRecursive(Found, *Folder, Pattern, true, false);
            Paths.Append(Found);
        }
        Paths.Sort();
        if (Paths.Num() > MaxFiles)
        {
            Paths.SetNum(MaxFiles);
        }
        TArray<FUEAssistModelFile> Files;
        for (const FString& Path : Paths)
        {
            Files.Add(ClassifyFile(Path));
        }
        return Group(Files);
    }

}

namespace UEAssist::ModelLibrary
{
    void Apply(const FUEAssistModelImport& Import, UUEAssistSettings& Settings)
    {
        // Oldest first so that the first text model of the folder ends at the top of the recent list.
        for (int32 Index = Import.TextModels.Num() - 1; Index >= 0; --Index)
        {
            Settings.RememberModel(Import.TextModels[Index].Model);
        }
        if (Import.TextModels.Num() > 0 && !FPaths::FileExists(Settings.GetMainModel()))
        {
            Settings.MainModelPath.FilePath = Import.TextModels[0].Model;
        }
        if (!Import.HasImageSetup())
        {
            return;
        }
        // Distilled models (Turbo, Lightning, LCM, Schnell) run in a few steps without CFG.
        const FString Main = FPaths::GetBaseFilename(Import.ImageCheckpoint.IsEmpty() ? Import.DiffusionModel : Import.ImageCheckpoint).ToLower();
        const bool bFast = Main.Contains(TEXT("turbo")) || Main.Contains(TEXT("lightning")) || Main.Contains(TEXT("lcm")) || Main.Contains(TEXT("schnell"));
        Settings.ImageModelPath.FilePath = Import.ImageCheckpoint;
        Settings.ImageDiffusionModelPath.FilePath = Import.DiffusionModel;
        Settings.ImageVaePath.FilePath = Import.Vae;
        Settings.ImageClipLPath.FilePath = Import.ClipL;
        Settings.ImageT5Path.FilePath = Import.T5;
        Settings.ImageLlmPath.FilePath = Import.Llm;
        if (!Import.ImageCheckpoint.IsEmpty())
        {
            // SD-Turbo is 512 px, SDXL (Turbo included) 1024 px.
            Settings.ImageWidth = Settings.ImageHeight = Import.bSdxl ? 1024 : 512;
            Settings.ImageSteps = bFast ? 4 : (Import.bSdxl ? 30 : 20);
            Settings.ImageCfgScale = bFast ? 1.0f : 7.0f;
        }
        else
        {
            // Flux, Qwen-Image, Z-Image: 1024 px, guidance built into the model (CFG 1); SD3 keeps a small CFG.
            const bool bSd3 = Main.Contains(TEXT("sd3"));
            Settings.ImageWidth = Settings.ImageHeight = 1024;
            Settings.ImageSteps = bFast ? 4 : 20;
            Settings.ImageCfgScale = bSd3 && !bFast ? 4.5f : 1.0f;
        }
    }
}

FString FUEAssistModelImport::Describe() const
{
    TArray<FString> Lines;
    for (const FTextModel& Text : TextModels)
    {
        Lines.Add(FString::Printf(TEXT("Texte : %s%s"), *FPaths::GetCleanFilename(Text.Model),
            Text.Projector.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(" + vision (%s)"), *FPaths::GetCleanFilename(Text.Projector))));
    }
    if (!ImageCheckpoint.IsEmpty())
    {
        Lines.Add(FString::Printf(TEXT("Image : %s (%s, fichier complet)"), *FPaths::GetCleanFilename(ImageCheckpoint), bSdxl ? TEXT("SDXL, 1024 px") : TEXT("SD")));
    }
    else if (!DiffusionModel.IsEmpty())
    {
        TArray<FString> Parts = { FPaths::GetCleanFilename(DiffusionModel) };
        for (const TPair<const TCHAR*, const FString*> Part : { TPair<const TCHAR*, const FString*>(TEXT("VAE"), &Vae), TPair<const TCHAR*, const FString*>(TEXT("CLIP-L"), &ClipL),
            TPair<const TCHAR*, const FString*>(TEXT("T5"), &T5), TPair<const TCHAR*, const FString*>(TEXT("LLM"), &Llm) })
        {
            if (!Part.Value->IsEmpty())
            {
                Parts.Add(FString::Printf(TEXT("%s %s"), Part.Key, *FPaths::GetCleanFilename(*Part.Value)));
            }
        }
        Lines.Add(TEXT("Image : ") + FString::Join(Parts, TEXT(", ")));
        if (Vae.IsEmpty())
        {
            Lines.Add(TEXT("  (pas de VAE trouvé : ajoute-le dans le dossier ou dans les réglages)"));
        }
    }
    if (Unknown.Num() > 0)
    {
        Lines.Add(FString::Printf(TEXT("Non reconnus : %d fichier(s)"), Unknown.Num()));
    }
    return Lines.IsEmpty() ? FString(TEXT("Aucun modèle reconnu dans ce dossier.")) : FString::Join(Lines, TEXT("\n"));
}
