#include "Media/UEAssistMediaImporter.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "AutomatedAssetImportData.h"
#include "Editor.h"
#include "UEAssistSettings.h"
#include "Engine/StaticMesh.h"
#include "FileMediaSource.h"
#include "HAL/FileManager.h"
#include "MediaPlayer.h"
#include "MediaTexture.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "ObjectTools.h"
#include "PhysicsEngine/BodySetup.h"
#include "Runtime/UEAssistConfirm.h"
#include "Runtime/UEAssistProjectMemory.h"
#include "StaticMeshEditorSubsystem.h"
#include "StaticMeshEditorSubsystemHelpers.h"
#include "Runtime/UEAssistRunLogger.h"
#include "UObject/Package.h"

#define LOCTEXT_NAMESPACE "UEAssistMediaImporter"

namespace
{
    bool HasExtension(const FString& File, std::initializer_list<const TCHAR*> Extensions)
    {
        const FString Extension = FPaths::GetExtension(File).ToLower();
        for (const TCHAR* Candidate : Extensions)
        {
            if (Extension == Candidate)
            {
                return true;
            }
        }
        return false;
    }

    FString AssetBaseName(const FString& File)
    {
        const FString Clean = ObjectTools::SanitizeObjectName(FPaths::GetBaseFilename(File)).Left(40);
        return FString::Printf(TEXT("%s_%s"), *Clean, *FDateTime::Now().ToString(TEXT("%H%M%S")));
    }

    template<typename TAsset>
    TAsset* CreateAsset(const FString& Folder, const FString& AssetName)
    {
        UPackage* Package = CreatePackage(*(Folder + TEXT("/") + AssetName));
        if (!Package)
        {
            return nullptr;
        }
        TAsset* Asset = NewObject<TAsset>(Package, *AssetName, RF_Public | RF_Standalone | RF_Transactional);
        if (Asset)
        {
            FAssetRegistryModule::AssetCreated(Asset);
            Package->MarkPackageDirty();
        }
        return Asset;
    }
}

FString FUEAssistMediaImporter::PostProcessStaticMesh(UStaticMesh* Mesh, const FImport3DOptions& Options)
{
    if (!Mesh || !GEditor)
    {
        return FString();
    }
    TArray<FString> Notes;
    UStaticMeshEditorSubsystem* MeshEditor = GEditor->GetEditorSubsystem<UStaticMeshEditorSubsystem>();

    // Generated models come in arbitrary units: scale the largest dimension to the requested size.
    if (Options.TargetSizeCm > 0.0f && Mesh->GetNumSourceModels() > 0)
    {
        const FVector Size = Mesh->GetBoundingBox().GetSize();
        const double Largest = Size.GetMax();
        if (Largest > UE_KINDA_SMALL_NUMBER)
        {
            const double Factor = Options.TargetSizeCm / Largest;
            for (int32 Lod = 0; Lod < Mesh->GetNumSourceModels(); ++Lod)
            {
                Mesh->GetSourceModel(Lod).BuildSettings.BuildScale3D *= Factor;
            }
            Mesh->Build(true);
            Mesh->PostEditChange();
            Notes.Add(FString::Printf(TEXT("échelle x%.3g"), Factor));
        }
    }
    if (MeshEditor && Options.bNanite)
    {
        FMeshNaniteSettings Nanite = MeshEditor->GetNaniteSettings(Mesh);
        Nanite.bEnabled = true;
        MeshEditor->SetNaniteSettings(Mesh, Nanite, true);
        Notes.Add(TEXT("Nanite"));
    }
    const UBodySetup* Body = Mesh->GetBodySetup();
    if (MeshEditor && Options.bCollision && (!Body || Body->AggGeom.GetElementCount() == 0))
    {
        MeshEditor->AddSimpleCollisionsWithNotification(Mesh, EScriptCollisionShapeType::Box, true);
        Notes.Add(TEXT("collision boîte"));
    }
    Mesh->MarkPackageDirty();
    return FString::Join(Notes, TEXT(", "));
}

FUEAssistToolResult FUEAssistMediaImporter::Import(const FUEAssistMediaResult& Media, const FString& Prompt, const FString& ImportAs)
{
    FUEAssistToolResult Result;
    if (Media.Files.IsEmpty())
    {
        Result.Message = TEXT("Aucun fichier à importer.");
        return Result;
    }

    const FString FileList = FString::Join(Media.Files, TEXT("\n  "));
    if (ImportAs == TEXT("none"))
    {
        Result.bSuccess = true;
        Result.Message = TEXT("Fichiers générés :\n  ") + FileList;
        return Result;
    }

    const UUEAssistProjectSettings* Rules = GetDefault<UUEAssistProjectSettings>();
    const FString Root = Rules->GetPrimaryRoot();
    if (Root.IsEmpty() || !FPackageName::IsValidLongPackageName(Root))
    {
        Result.Message = TEXT("Aucune racine autorisée valide pour importer (règles du projet). Fichiers conservés :\n  ") + FileList;
        return Result;
    }
    const FString Destination = Root + (Media.Kind == UEAssist::MediaKind::Video ? TEXT("/Generated/Videos")
        : (Media.Kind == UEAssist::MediaKind::Model3D ? TEXT("/Generated/Models") : TEXT("/Generated/Images")));

    if (Rules->bConfirmBeforeWrite)
    {
        const FText Question = FText::Format(LOCTEXT("ConfirmImport", "Importer {0} fichier(s) généré(s) par {1} dans {2} ?"),
            FText::AsNumber(Media.Files.Num()), FText::FromString(Media.Source), FText::FromString(Destination));
        if (!UEAssist::Confirm(LOCTEXT("ConfirmImportTitle", "Importer dans Unreal"), Question))
        {
            Result.bCancelled = true;
            Result.Message = TEXT("Import annulé. Fichiers conservés :\n  ") + FileList;
            return Result;
        }
    }

    TArray<FString> Imported;
    TArray<FString> Skipped;
    FString ProvenanceError;
    auto RecordProvenance = [&](const FString& AssetPath)
    {
        Imported.Add(AssetPath);
        if (!FUEAssistProjectMemory::AppendProvenance(AssetPath, Media.Source, Media.Model, Prompt, Media.License, ProvenanceError))
        {
            FUEAssistRunLogger::Append(TEXT("Provenance non enregistrée : ") + ProvenanceError);
        }
    };

    TArray<FString> Images;
    TArray<FString> Models;
    for (const FString& File : Media.Files)
    {
        if (HasExtension(File, { TEXT("glb"), TEXT("gltf"), TEXT("fbx"), TEXT("obj") }))
        {
            // Project naming: SM_AI_<source name>_<time> (Interchange names the mesh after the file).
            const FString Renamed = FPaths::Combine(FPaths::GetPath(File), TEXT("SM_AI_") + AssetBaseName(File) + TEXT(".") + FPaths::GetExtension(File));
            if (IFileManager::Get().Copy(*Renamed, *File) == COPY_OK)
            {
                Models.Add(Renamed);
            }
            else
            {
                Skipped.Add(File);
            }
        }
        else if (HasExtension(File, { TEXT("png"), TEXT("jpg"), TEXT("jpeg"), TEXT("tga"), TEXT("exr"), TEXT("bmp"), TEXT("hdr"), TEXT("psd") }))
        {
            // A 3D job may also return preview renders or loose textures: keep them next to the model.
            if (Media.Kind == UEAssist::MediaKind::Model3D)
            {
                Skipped.Add(File);
                continue;
            }
            // Project naming: T_AI_<source name>_<time>.
            const FString Renamed = FPaths::Combine(FPaths::GetPath(File), TEXT("T_AI_") + AssetBaseName(File) + TEXT(".") + FPaths::GetExtension(File));
            if (IFileManager::Get().Copy(*Renamed, *File) == COPY_OK)
            {
                Images.Add(Renamed);
            }
        }
        else if (HasExtension(File, { TEXT("mp4"), TEXT("webm"), TEXT("mov"), TEXT("avi"), TEXT("mkv") }))
        {
            const FString Base = AssetBaseName(File);
            const FString MovieDir = FPaths::Combine(FPaths::ProjectContentDir(), TEXT("Movies"), TEXT("UE_ASSIST"));
            const FString MovieFile = FPaths::ConvertRelativePathToFull(FPaths::Combine(MovieDir, Base + TEXT(".") + FPaths::GetExtension(File)));
            IFileManager::Get().MakeDirectory(*MovieDir, true);
            if (IFileManager::Get().Copy(*MovieFile, *File) != COPY_OK)
            {
                Skipped.Add(File);
                continue;
            }
            UFileMediaSource* Source = CreateAsset<UFileMediaSource>(Destination, TEXT("MS_AI_") + Base);
            UMediaPlayer* Player = CreateAsset<UMediaPlayer>(Destination, TEXT("MP_AI_") + Base);
            UMediaTexture* Texture = CreateAsset<UMediaTexture>(Destination, TEXT("MT_AI_") + Base);
            if (!Source || !Player || !Texture)
            {
                Skipped.Add(File);
                continue;
            }
            Source->SetFilePath(MovieFile);
            Texture->SetMediaPlayer(Player);
            Texture->UpdateResource();
            RecordProvenance(Source->GetPathName());
            Imported.Add(Player->GetPathName());
            Imported.Add(Texture->GetPathName());
        }
        else
        {
            Skipped.Add(File);
        }
    }

    if (Images.Num() > 0)
    {
        UAutomatedAssetImportData* ImportData = NewObject<UAutomatedAssetImportData>();
        ImportData->Filenames = Images;
        ImportData->DestinationPath = Destination;
        ImportData->bReplaceExisting = false;
        IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get();
        for (UObject* Asset : AssetTools.ImportAssetsAutomated(ImportData))
        {
            if (Asset)
            {
                Asset->MarkPackageDirty();
                RecordProvenance(Asset->GetPathName());
            }
        }
        for (const FString& Copy : Images)
        {
            IFileManager::Get().Delete(*Copy, false, true, true);
        }
    }

    if (Models.Num() > 0)
    {
        UAutomatedAssetImportData* ImportData = NewObject<UAutomatedAssetImportData>();
        ImportData->Filenames = Models;
        ImportData->DestinationPath = Destination;
        ImportData->bReplaceExisting = false;
        IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get();
        const TArray<UObject*> Assets = AssetTools.ImportAssetsAutomated(ImportData);
        const UUEAssistSettings* Settings = GetDefault<UUEAssistSettings>();
        FImport3DOptions Options;
        Options.bCollision = Settings->bImport3DCollision;
        Options.bNanite = Settings->bImport3DNanite;
        Options.TargetSizeCm = Settings->Import3DTargetSizeCm;
        for (UObject* Asset : Assets)
        {
            if (!Asset)
            {
                continue;
            }
            Asset->MarkPackageDirty();
            if (UStaticMesh* Mesh = Cast<UStaticMesh>(Asset))
            {
                const FString Note = PostProcessStaticMesh(Mesh, Options);
                RecordProvenance(Mesh->GetPathName());
                Imported.Last() += TEXT(" (maillage statique") + (Note.IsEmpty() ? FString() : TEXT(" : ") + Note) + TEXT(")");
            }
            else
            {
                // Materials and textures extracted from the model.
                RecordProvenance(Asset->GetPathName());
            }
        }
        for (const FString& Copy : Models)
        {
            IFileManager::Get().Delete(*Copy, false, true, true);
        }
        if (Assets.IsEmpty())
        {
            Skipped.Append(Models);
        }
    }

    Result.bSuccess = Imported.Num() > 0;
    Result.Message = Imported.Num() > 0
        ? TEXT("Assets créés (non sauvegardés) :\n  ") + FString::Join(Imported, TEXT("\n  "))
        : TEXT("Aucun asset importé.");
    if (Skipped.Num() > 0)
    {
        Result.Message += TEXT("\nFichiers non importés (conservés sur disque) :\n  ") + FString::Join(Skipped, TEXT("\n  "));
    }
    Result.Message += TEXT("\nFichiers source :\n  ") + FileList;
    return Result;
}

#undef LOCTEXT_NAMESPACE
