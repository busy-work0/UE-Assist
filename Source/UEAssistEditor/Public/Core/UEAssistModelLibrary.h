#pragma once

#include "CoreMinimal.h"

class UUEAssistSettings;

/** What a model file contains, read from its tensor names (not from its file name). */
enum class EUEAssistModelFileKind : uint8
{
    Unknown,
    // Chat / instruct LLM (GGUF with an architecture and layers).
    TextModel,
    // Vision projector of a text model (mmproj).
    VisionProjector,
    // Complete image checkpoint: diffusion model + VAE + text encoder in one file (SD 1.x/2.x, SDXL, Turbo).
    ImageCheckpoint,
    // Diffusion model alone (Flux, SD3, Qwen-Image, Z-Image...): needs a VAE and text encoders.
    DiffusionModel,
    Vae,
    ClipTextEncoder,
    T5TextEncoder,
    // LLM used as a text encoder by some image models (Qwen-Image, Flux 2, Z-Image).
    LlmTextEncoder
};

struct FUEAssistModelFile
{
    FString Path;
    EUEAssistModelFileKind Kind = EUEAssistModelFileKind::Unknown;
    int64 Bytes = 0;
    // Image checkpoints: SDXL (1024 px) rather than SD 1.x/2.x (512 px).
    bool bSdxl = false;
};

/** What a folder of models gives once grouped: text models with their projectors, and an image setup. */
struct FUEAssistModelImport
{
    struct FTextModel
    {
        FString Model;
        FString Projector;
    };
    TArray<FTextModel> TextModels;
    FString ImageCheckpoint;
    bool bSdxl = false;
    FString DiffusionModel;
    FString Vae;
    FString ClipL;
    FString T5;
    FString Llm;
    TArray<FString> Unknown;

    bool HasImageSetup() const { return !ImageCheckpoint.IsEmpty() || !DiffusionModel.IsEmpty(); }
    // Human summary for the confirmation ("2 modèles de texte (1 avec vision), image : SDXL...").
    FString Describe() const;
};

namespace UEAssist::ModelLibrary
{
    // Classification from tensor-name roots (see UEAssist::Gguf::TensorRoot) and, for GGUF, the architecture.
    UEASSISTEDITOR_API EUEAssistModelFileKind ClassifyRoots(const TArray<FString>& Roots, const FString& Architecture, bool bHasLayers);
    // Reads the header of a .gguf or .safetensors file (a few MB at most) and classifies it.
    UEASSISTEDITOR_API FUEAssistModelFile ClassifyFile(const FString& Path);
    // Tensor names of a safetensors file (8-byte little-endian header length, then a JSON header).
    UEASSISTEDITOR_API bool ReadSafetensorsNames(const FString& Path, TArray<FString>& OutNames);
    // Every model file of a folder (subfolders included, at most MaxFiles) grouped into text models and an image setup.
    UEASSISTEDITOR_API FUEAssistModelImport ScanFolder(const FString& Folder, int32 MaxFiles = 200);
    UEASSISTEDITOR_API FUEAssistModelImport Group(const TArray<FUEAssistModelFile>& Files);
    UEASSISTEDITOR_API const TCHAR* KindLabel(EUEAssistModelFileKind Kind);
    // Applies an import: text models added to the list (the first becomes the main model when none is usable),
    // image setup replaced as a whole (paths, size, steps, CFG matched to the model family). Does not save the config.
    UEASSISTEDITOR_API void Apply(const FUEAssistModelImport& Import, UUEAssistSettings& Settings);
}
