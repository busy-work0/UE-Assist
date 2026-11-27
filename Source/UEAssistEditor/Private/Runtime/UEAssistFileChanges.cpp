#include "Runtime/UEAssistFileChanges.h"

#include "Core/UEAssistDiff.h"
#include "Core/UEAssistJson.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace UEAssist::Files
{
    FString DefaultBackupRoot()
    {
        return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("UE_ASSIST"), TEXT("backups"));
    }

    bool ValidatePath(const FString& RawPath, const TArray<FString>& AllowedDirs, FString& OutRelative, FString& OutError)
    {
        FString Path = RawPath.TrimStartAndEnd().Replace(TEXT("\\"), TEXT("/"));
        while (Path.StartsWith(TEXT("./")))
        {
            Path.RightChopInline(2);
        }
        if (Path.IsEmpty() || Path.Contains(TEXT(":")) || Path.StartsWith(TEXT("/")))
        {
            OutError = FString::Printf(TEXT("Chemin refusé (absolu ou vide) : %s"), *RawPath);
            return false;
        }
        TArray<FString> Segments;
        Path.ParseIntoArray(Segments, TEXT("/"), true);
        for (const FString& Segment : Segments)
        {
            if (Segment == TEXT("..") || Segment == TEXT(".") || Segment.Equals(TEXT("Intermediate"), ESearchCase::IgnoreCase) || Segment.Equals(TEXT("Binaries"), ESearchCase::IgnoreCase))
            {
                OutError = FString::Printf(TEXT("Chemin refusé : %s"), *RawPath);
                return false;
            }
        }
        Path = FString::Join(Segments, TEXT("/"));

        const FString Extension = FPaths::GetExtension(Path).ToLower();
        if (Extension != TEXT("h") && Extension != TEXT("hpp") && Extension != TEXT("cpp") && Extension != TEXT("inl"))
        {
            OutError = FString::Printf(TEXT("Seuls les fichiers C++ (.h, .hpp, .cpp, .inl) sont modifiables : %s (Build.cs, Target.cs et .uproject restent au niveau projet critique)."), *Path);
            return false;
        }

        for (const FString& RawDir : AllowedDirs)
        {
            FString Dir = RawDir.TrimStartAndEnd().Replace(TEXT("\\"), TEXT("/"));
            while (Dir.EndsWith(TEXT("/")))
            {
                Dir.LeftChopInline(1);
            }
            if (!Dir.IsEmpty() && Path.StartsWith(Dir + TEXT("/"), ESearchCase::IgnoreCase))
            {
                OutRelative = Path;
                return true;
            }
        }
        OutError = FString::Printf(TEXT("Hors des dossiers de code autorisés (%s) : %s"), *FString::Join(AllowedDirs, TEXT(", ")), *Path);
        return false;
    }

    void LoadCurrent(const FString& BaseDir, TArray<FUEAssistFileChange>& Files)
    {
        for (FUEAssistFileChange& File : Files)
        {
            const FString FullPath = FPaths::Combine(BaseDir, File.Path);
            File.bExisted = FPaths::FileExists(FullPath);
            File.OldContent.Reset();
            if (File.bExisted)
            {
                FFileHelper::LoadFileToString(File.OldContent, *FullPath);
            }
        }
    }

    FString BuildDiff(const TArray<FUEAssistFileChange>& Files)
    {
        FString Text;
        for (const FUEAssistFileChange& File : Files)
        {
            Diff::FStats Stats;
            const FString FileDiff = Diff::Unified(File.OldContent, File.NewContent, File.Path, &Stats);
            Text += FString::Printf(TEXT("%s %s (+%d / -%d)\n"), File.bExisted ? TEXT("[modifié]") : TEXT("[nouveau]"), *File.Path, Stats.Added, Stats.Removed);
            Text += FileDiff.IsEmpty() ? TEXT("(aucun changement)\n") : FileDiff;
            Text += TEXT("\n");
        }
        return Text;
    }

    bool Apply(const FString& BaseDir, const FString& BackupRoot, const FString& TaskId, const TArray<FUEAssistFileChange>& Files, FString& OutError)
    {
        IFileManager& FileManager = IFileManager::Get();
        const FString TaskBackup = FPaths::Combine(BackupRoot, TaskId);
        const FString ManifestPath = FPaths::Combine(TaskBackup, TEXT("manifest.json"));

        // Keep the first backup of a task: later correction attempts must roll back to the original state.
        TSharedPtr<FJsonObject> Manifest;
        FString ManifestText;
        if (FFileHelper::LoadFileToString(ManifestText, *ManifestPath))
        {
            Manifest = Json::Parse(ManifestText);
        }
        if (!Manifest.IsValid())
        {
            Manifest = MakeShared<FJsonObject>();
            Manifest->SetArrayField(TEXT("files"), TArray<TSharedPtr<FJsonValue>>());
        }
        TArray<TSharedPtr<FJsonValue>> Entries = Manifest->GetArrayField(TEXT("files"));
        TSet<FString> Known;
        for (const TSharedPtr<FJsonValue>& Entry : Entries)
        {
            Known.Add(Entry->AsObject()->GetStringField(TEXT("path")));
        }

        for (const FUEAssistFileChange& File : Files)
        {
            if (Known.Contains(File.Path))
            {
                continue;
            }
            const FString Source = FPaths::Combine(BaseDir, File.Path);
            const bool bExists = FPaths::FileExists(Source);
            if (bExists && FileManager.Copy(*FPaths::Combine(TaskBackup, TEXT("files"), File.Path), *Source) != COPY_OK)
            {
                OutError = FString::Printf(TEXT("Copie de sauvegarde impossible : %s"), *File.Path);
                return false;
            }
            TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
            Entry->SetStringField(TEXT("path"), File.Path);
            Entry->SetBoolField(TEXT("existed"), bExists);
            Entries.Add(MakeShared<FJsonValueObject>(Entry));
            Known.Add(File.Path);
        }
        Manifest->SetStringField(TEXT("task_id"), TaskId);
        Manifest->SetArrayField(TEXT("files"), Entries);
        FileManager.MakeDirectory(*TaskBackup, true);
        if (!FFileHelper::SaveStringToFile(Json::Serialize(Manifest.ToSharedRef()), *ManifestPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
        {
            OutError = TEXT("Manifeste de sauvegarde impossible à écrire.");
            return false;
        }

        for (const FUEAssistFileChange& File : Files)
        {
            const FString Target = FPaths::Combine(BaseDir, File.Path);
            FileManager.MakeDirectory(*FPaths::GetPath(Target), true);
            if (!FFileHelper::SaveStringToFile(File.NewContent, *Target, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
            {
                OutError = FString::Printf(TEXT("Écriture impossible : %s"), *File.Path);
                return false;
            }
        }
        return true;
    }

    bool HasBackup(const FString& BackupRoot, const FString& TaskId)
    {
        return FPaths::FileExists(FPaths::Combine(BackupRoot, TaskId, TEXT("manifest.json")));
    }

    bool Rollback(const FString& BaseDir, const FString& BackupRoot, const FString& TaskId, FString& OutMessage)
    {
        const FString TaskBackup = FPaths::Combine(BackupRoot, TaskId);
        FString ManifestText;
        if (!FFileHelper::LoadFileToString(ManifestText, *FPaths::Combine(TaskBackup, TEXT("manifest.json"))))
        {
            OutMessage = TEXT("Aucune sauvegarde pour cette tâche.");
            return false;
        }
        const TSharedPtr<FJsonObject> Manifest = Json::Parse(ManifestText);
        const TArray<TSharedPtr<FJsonValue>>* Entries = nullptr;
        if (!Manifest.IsValid() || !Manifest->TryGetArrayField(TEXT("files"), Entries) || !Entries)
        {
            OutMessage = TEXT("Manifeste de sauvegarde illisible.");
            return false;
        }

        int32 Restored = 0;
        int32 Deleted = 0;
        TArray<FString> Failures;
        for (const TSharedPtr<FJsonValue>& Entry : *Entries)
        {
            const FString Path = Entry->AsObject()->GetStringField(TEXT("path"));
            const bool bExisted = Entry->AsObject()->GetBoolField(TEXT("existed"));
            const FString Target = FPaths::Combine(BaseDir, Path);
            if (bExisted)
            {
                if (IFileManager::Get().Copy(*Target, *FPaths::Combine(TaskBackup, TEXT("files"), Path)) == COPY_OK)
                {
                    ++Restored;
                }
                else
                {
                    Failures.Add(Path);
                }
            }
            else if (IFileManager::Get().Delete(*Target, false, true, true) || !FPaths::FileExists(Target))
            {
                ++Deleted;
            }
            else
            {
                Failures.Add(Path);
            }
        }
        OutMessage = FString::Printf(TEXT("%d fichier(s) restauré(s), %d fichier(s) créé(s) par la tâche supprimé(s)."), Restored, Deleted);
        if (Failures.Num() > 0)
        {
            OutMessage += TEXT(" Échecs : ") + FString::Join(Failures, TEXT(", "));
        }
        return Failures.IsEmpty();
    }

    TArray<FString> ListSourceFiles(const FString& BaseDir, const TArray<FString>& AllowedDirs, int32 MaxFiles)
    {
        TArray<FString> Result;
        for (const FString& Dir : AllowedDirs)
        {
            TArray<FString> Found;
            IFileManager::Get().FindFilesRecursive(Found, *FPaths::Combine(BaseDir, Dir), TEXT("*.*"), true, false);
            for (const FString& FullPath : Found)
            {
                const FString Extension = FPaths::GetExtension(FullPath).ToLower();
                if (Extension != TEXT("h") && Extension != TEXT("cpp") && Extension != TEXT("hpp") && Extension != TEXT("inl") && Extension != TEXT("cs"))
                {
                    continue;
                }
                FString Relative = FPaths::ConvertRelativePathToFull(FullPath);
                FString Base = FPaths::ConvertRelativePathToFull(BaseDir);
                if (!Base.EndsWith(TEXT("/")))
                {
                    Base += TEXT("/");
                }
                FPaths::MakePathRelativeTo(Relative, *Base);
                Result.Add(FString::Printf(TEXT("%s (%lld o)"), *Relative.Replace(TEXT("\\"), TEXT("/")), IFileManager::Get().FileSize(*FullPath)));
                if (Result.Num() >= MaxFiles)
                {
                    return Result;
                }
            }
        }
        Result.Sort();
        return Result;
    }

    bool OnlyExistingImplementationFiles(const TArray<FUEAssistFileChange>& Files)
    {
        for (const FUEAssistFileChange& File : Files)
        {
            if (!File.bExisted || FPaths::GetExtension(File.Path).ToLower() != TEXT("cpp"))
            {
                return false;
            }
        }
        return Files.Num() > 0;
    }
}
