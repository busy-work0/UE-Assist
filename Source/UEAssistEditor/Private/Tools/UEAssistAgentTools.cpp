#include "Tools/UEAssistAgentTools.h"

#include "AI/UEAssistPython.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Components/ActorComponent.h"
#include "Core/UEAssistAttachments.h"
#include "Core/UEAssistJson.h"
#include "Core/UEAssistReflection.h"
#include "Editor.h"
#include "EngineUtils.h"
#include "Engine/Level.h"
#include "Engine/Selection.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/OutputDeviceRedirector.h"
#include "Misc/Paths.h"
#include "Misc/StringOutputDevice.h"
#include "Runtime/UEAssistConfirm.h"
#include "Runtime/UEAssistRunLogger.h"
#include "ScopedTransaction.h"
#include "Tools/UEAssistVerify.h"
#include "UEAssistSettings.h"

#define LOCTEXT_NAMESPACE "UEAssistAgentTools"

namespace
{
    constexpr int32 MaxListed = 150;
    constexpr int32 MaxFileChars = 48000;

    FUEAssistToolParam TextParam(const TCHAR* Name, const TCHAR* Description)
    {
        FUEAssistToolParam Param;
        Param.Name = Name;
        Param.Type = TEXT("string");
        Param.Description = Description;
        return Param;
    }

    FString Arg(const TSharedPtr<FJsonObject>& Args, const TCHAR* Name)
    {
        FString Value;
        if (Args.IsValid())
        {
            Args->TryGetStringField(Name, Value);
        }
        return Value.TrimStartAndEnd();
    }

    UWorld* EditorWorld()
    {
        return GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
    }

    // "100 200 50", "100,200,50" or "(X=100,Y=200,Z=50)"; empty: unchanged.
    bool ParseTriple(const FString& Text, double& A, double& B, double& C)
    {
        FString Clean = Text;
        for (const TCHAR* Token : { TEXT("("), TEXT(")"), TEXT("X="), TEXT("Y="), TEXT("Z="), TEXT("Pitch="), TEXT("Yaw="), TEXT("Roll="), TEXT(",") })
        {
            Clean.ReplaceInline(Token, TEXT(" "), ESearchCase::IgnoreCase);
        }
        TArray<FString> Parts;
        Clean.ParseIntoArrayWS(Parts);
        if (Parts.Num() != 3 || !Parts[0].IsNumeric() || !Parts[1].IsNumeric() || !Parts[2].IsNumeric())
        {
            return false;
        }
        A = FCString::Atod(*Parts[0]);
        B = FCString::Atod(*Parts[1]);
        C = FCString::Atod(*Parts[2]);
        return true;
    }

    FString Vec(const FVector& V)
    {
        return FString::Printf(TEXT("(%.0f, %.0f, %.0f)"), V.X, V.Y, V.Z);
    }

    bool IsBuildOutput(const FString& RelativePath)
    {
        for (const TCHAR* Dir : { TEXT("Binaries/"), TEXT("Intermediate/"), TEXT("Saved/"), TEXT("DerivedDataCache/"), TEXT(".git/"), TEXT(".vs/") })
        {
            if (RelativePath.StartsWith(Dir, ESearchCase::IgnoreCase) || RelativePath.Contains(FString(TEXT("/")) + Dir, ESearchCase::IgnoreCase))
            {
                return true;
            }
        }
        return false;
    }
}

FUEAssistAgentTools::FUEAssistAgentTools(TSharedPtr<FUEAssistToolRegistry> InRegistry)
    : Registry(InRegistry)
{
    AddSpec(TEXT("get_level_info"), TEXT("Current level, allowed roots, number of actors, selected actors."), false, {});
    AddSpec(TEXT("list_actors"), TEXT("Actors of the current level: label [class] at (x, y, z). Filter on label or class (\"\" = all)."), false,
        { TextParam(TEXT("filter"), TEXT("Part of a label or class name, or \"\".")) });
    AddSpec(TEXT("get_actor"), TEXT("One actor: class, transform, components and editable properties with their current values."), false,
        { TextParam(TEXT("actor"), TEXT("Actor label or name.")), TextParam(TEXT("filter"), TEXT("Part of a property name, or \"\" for all.")) });
    AddSpec(TEXT("list_assets"), TEXT("Assets under a content path (recursive), optionally of a class."), false,
        { TextParam(TEXT("path"), TEXT("Content path, e.g. /Game or /Game/Props.")), TextParam(TEXT("class_filter"), TEXT("Part of a class name (StaticMesh, Material, Texture2D...) or \"\".")) });
    AddSpec(TEXT("list_files"), TEXT("Files of a project folder (Source, Config, Content/Python...), recursive."), false,
        { TextParam(TEXT("dir"), TEXT("Folder relative to the project, e.g. Source or Config.")) });
    AddSpec(TEXT("read_file"), TEXT("Text of a project file (code, config, document)."), false,
        { TextParam(TEXT("path"), TEXT("File relative to the project, e.g. Source/MyGame/MyActor.h.")) });
    AddSpec(TEXT("set_property"), TEXT("Sets an editable property of an actor or of one of its components, like the Details panel. Use get_actor first to see names and value formats."), true,
        { TextParam(TEXT("actor"), TEXT("Actor label or name.")),
          TextParam(TEXT("property"), TEXT("Property name, or Component.Property (e.g. LightComponent.Intensity, Root.RelativeScale3D).")),
          TextParam(TEXT("value"), TEXT("New value in Unreal text format.")) });
    AddSpec(TEXT("transform_actor"), TEXT("Moves, rotates or scales an actor. Each value is \"x y z\" (cm, degrees pitch yaw roll, scale) or \"\" to keep it."), true,
        { TextParam(TEXT("actor"), TEXT("Actor label or name.")), TextParam(TEXT("location"), TEXT("\"x y z\" in cm or \"\".")),
          TextParam(TEXT("rotation"), TEXT("\"pitch yaw roll\" in degrees or \"\".")), TextParam(TEXT("scale"), TEXT("\"x y z\" or \"\".")) });
    AddSpec(TEXT("delete_actor"), TEXT("Deletes one actor (always confirmed, refused when the project rules forbid deletions)."), true,
        { TextParam(TEXT("actor"), TEXT("Actor label or name.")) });
    AddSpec(TEXT("run_python"), TEXT("Runs an Unreal Editor Python script (module unreal) in one undoable transaction: anything the other tools cannot do (assets, materials, meshes, procedural geometry...)."), true,
        { TextParam(TEXT("summary"), TEXT("What the script does, in the user's language.")), TextParam(TEXT("script"), TEXT("Complete Python script; print() a short result.")) });
    AddSpec(TEXT("console_command"), TEXT("Runs an editor console command (stat, r.*, show flags...). Always confirmed."), true,
        { TextParam(TEXT("command"), TEXT("Console command.")) });

    // The typed level tools (grid, scatter, floor, lighting, sandbox level, Blueprint compilation...) as agent tools.
    if (Registry.IsValid())
    {
        for (const FUEAssistToolDef& Tool : Registry->GetTools())
        {
            if (Tool.bPlannable && !Find(Tool.Name))
            {
                FUEAssistAgentToolSpec Spec;
                Spec.Name = Tool.Name;
                Spec.Description = Tool.Description;
                Spec.Params = Tool.Params;
                Spec.bWrites = Tool.Permission != EUEAssistPermission::Read;
                Specs.Add(Spec);
            }
        }
    }
    AddExtensionTools();
}

void FUEAssistAgentTools::AddExtensionTools()
{
    for (const IUEAssistExtension* Extension : UEAssist::Extensions::GetAll())
    {
        if (!Extension)
        {
            continue;
        }
        for (const FUEAssistExtensionTool& Tool : Extension->GetAgentTools())
        {
            // Built-in tools and final_answer cannot be replaced: the core keeps its guarantees.
            if (Tool.Spec.Name.IsEmpty() || !Tool.Execute || Find(Tool.Spec.Name) || Tool.Spec.Name == UEAssist::Agent::FinalTool)
            {
                UE_LOG(LogTemp, Warning, TEXT("UE Assist: outil d'extension ignoré (%s de %s) : nom vide, déjà pris ou sans exécution."), *Tool.Spec.Name, *Extension->GetExtensionName());
                continue;
            }
            Specs.Add(Tool.Spec);
            ExtensionTools.Add(Tool.Spec.Name, Tool);
            ExtensionOfTool.Add(Tool.Spec.Name, Extension->GetExtensionName());
        }
    }
}

FString FUEAssistAgentTools::RunExtensionTool(const FString& Tool, const TSharedPtr<FJsonObject>& Args, bool& bOutError, FUEAssistVerification& OutCheck)
{
    const FUEAssistExtensionTool& Extension = ExtensionTools[Tool];
    if (!Extension.Spec.bWrites)
    {
        return Extension.Execute(Args, bOutError);
    }
    // Writes of an extension follow the same rules as the built-in tools: confirmation and one undoable transaction.
    bOutError = true;
    // The whole call: what the user approves is exactly what runs.
    const FString Call = UEAssist::Agent::DescribeCall(Tool, Args, 1000000);
    if (!ConfirmWrite(FString::Printf(TEXT("Outil d'extension : %s"), *ExtensionOfTool.FindRef(Tool)), Call, false))
    {
        return TEXT("Refused by the user.");
    }
    FString Observation;
    {
        const FScopedTransaction Transaction(FText::FromString(TEXT("UE Assist : ") + Tool));
        Observation = Extension.Execute(Args, bOutError);
    }
    // The extension's own read-back, after its transaction. Without one the write is "not verifiable" and its
    // observation stays exactly as the extension wrote it (no line added).
    if (!bOutError && Extension.Verify)
    {
        OutCheck = Extension.Verify(Args);
    }
    if (OutCheck.Verdict == EUEAssistVerdict::None)
    {
        OutCheck.Verdict = EUEAssistVerdict::NotVerifiable;
        OutCheck.Line.Reset();
    }
    return Observation;
}

void FUEAssistAgentTools::AddSpec(const TCHAR* Name, const TCHAR* Description, bool bWrites, std::initializer_list<FUEAssistToolParam> Params)
{
    FUEAssistAgentToolSpec Spec;
    Spec.Name = Name;
    Spec.Description = Description;
    Spec.bWrites = bWrites;
    Spec.Params = Params;
    Specs.Add(Spec);
}

const FUEAssistAgentToolSpec* FUEAssistAgentTools::Find(const FString& Name) const
{
    return Specs.FindByPredicate([&Name](const FUEAssistAgentToolSpec& Spec) { return Spec.Name == Name; });
}

FString FUEAssistAgentTools::Execute(const FString& Tool, const TSharedPtr<FJsonObject>& Args, bool& bOutError)
{
    FUEAssistVerification Check;
    return Execute(Tool, Args, bOutError, Check);
}

FString FUEAssistAgentTools::Execute(const FString& Tool, const TSharedPtr<FJsonObject>& Args, bool& bOutError, FUEAssistVerification& OutCheck)
{
    OutCheck = FUEAssistVerification();
    const FString Observation = Dispatch(Tool, Args, bOutError, OutCheck);
    const FUEAssistAgentToolSpec* Spec = Find(Tool);
    if (bOutError || !Spec || !Spec->bWrites)
    {
        // Reads, failures and refusals changed nothing: there is nothing to check.
        OutCheck = FUEAssistVerification();
        return Observation;
    }
    if (OutCheck.Verdict == EUEAssistVerdict::None)
    {
        // A write without a typed post-condition (Python, console commands other than variables): say so.
        OutCheck = UEAssist::Verify::NotVerifiable(TEXT("pas de relecture automatique pour cet outil ; inspecte l'état (get_actor, list_actors) si le résultat compte."));
    }
    return OutCheck.Line.IsEmpty() ? Observation : Observation + TEXT("\n") + OutCheck.Line;
}

bool FUEAssistAgentTools::IsForbiddenByRules(const FString& Tool) const
{
    const UUEAssistProjectSettings* Rules = GetDefault<UUEAssistProjectSettings>();
    if (Tool == TEXT("run_python"))
    {
        return !Rules->bAllowPythonScripts || !UEAssist::Python::IsAvailable();
    }
    if (Tool == TEXT("delete_actor"))
    {
        return !Rules->bAllowDeletion;
    }
    const FUEAssistToolDef* Def = Registry.IsValid() ? Registry->FindTool(Tool) : nullptr;
    return Def && Def->Permission == EUEAssistPermission::Destroy && !Rules->bAllowDeletion;
}

FString FUEAssistAgentTools::Dispatch(const FString& Tool, const TSharedPtr<FJsonObject>& Args, bool& bOutError, FUEAssistVerification& OutCheck)
{
    bOutError = false;
    if (!Find(Tool))
    {
        bOutError = true;
        return FString::Printf(TEXT("Unknown tool %s."), *Tool);
    }
    if (Tool == TEXT("get_level_info")) { return GetLevelInfo(); }
    if (Tool == TEXT("list_actors")) { return ListActors(Arg(Args, TEXT("filter"))); }
    if (Tool == TEXT("get_actor")) { return GetActor(Arg(Args, TEXT("actor")), Arg(Args, TEXT("filter")), bOutError); }
    if (Tool == TEXT("list_assets")) { return ListAssets(Arg(Args, TEXT("path")), Arg(Args, TEXT("class_filter")), bOutError); }
    if (Tool == TEXT("list_files")) { return ListFiles(Arg(Args, TEXT("dir")), bOutError); }
    if (Tool == TEXT("read_file")) { return ReadFile(Arg(Args, TEXT("path")), bOutError); }
    if (Tool == TEXT("set_property")) { return SetProperty(Arg(Args, TEXT("actor")), Arg(Args, TEXT("property")), Arg(Args, TEXT("value")), bOutError, OutCheck); }
    if (Tool == TEXT("transform_actor")) { return Args.IsValid() ? TransformActor(*Args, bOutError, OutCheck) : FString(); }
    if (Tool == TEXT("delete_actor")) { return DeleteActor(Arg(Args, TEXT("actor")), bOutError, OutCheck); }
    if (Tool == TEXT("run_python"))
    {
        FString Script;
        if (Args.IsValid())
        {
            Args->TryGetStringField(TEXT("script"), Script);
        }
        return RunPython(Arg(Args, TEXT("summary")), Script, bOutError);
    }
    if (Tool == TEXT("console_command")) { return RunConsole(Arg(Args, TEXT("command")), bOutError, OutCheck); }
    if (ExtensionTools.Contains(Tool)) { return RunExtensionTool(Tool, Args, bOutError, OutCheck); }
    return RunRegistryTool(Tool, Args, bOutError, OutCheck);
}

bool FUEAssistAgentTools::CanWriteLevel(FString& OutReason) const
{
    return Registry.IsValid() && Registry->CheckLevelWriteAccess(OutReason);
}

bool FUEAssistAgentTools::ConfirmWrite(const FString& Title, const FString& Detail, bool bAlways) const
{
    // Every agent write is confirmed, whatever the rule preset: what the agent reads (files, names, attachments)
    // may contain injected instructions, so the user stays the last check. Never shortened: what the user approves is
    // exactly what runs (the panel scrolls).
    (void)bAlways;
    return UEAssist::Confirm(FText::FromString(Title), FText::FromString(TEXT("L'agent UE Assist demande :\n\n") + Detail));
}

// --- Read tools -----------------------------------------------------------------------------------------------------

FString FUEAssistAgentTools::GetLevelInfo() const
{
    return Registry.IsValid() ? Registry->DescribeLevelContext() : FString(TEXT("No level information."));
}

FString FUEAssistAgentTools::ListActors(const FString& Filter) const
{
    UWorld* World = EditorWorld();
    if (!World)
    {
        return TEXT("No editor world is open.");
    }
    TArray<FString> Lines;
    int32 Matching = 0;
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        AActor* Actor = *It;
        if (!IsValid(Actor))
        {
            continue;
        }
        const FString Class = Actor->GetClass()->GetName();
        if (!Filter.IsEmpty() && !Actor->GetActorLabel().Contains(Filter) && !Class.Contains(Filter))
        {
            continue;
        }
        if (++Matching <= MaxListed)
        {
            Lines.Add(FString::Printf(TEXT("%s [%s] at %s"), *Actor->GetActorLabel(), *Class, *Vec(Actor->GetActorLocation())));
        }
    }
    FString Text = FString::Printf(TEXT("%d actor(s)%s.\n"), Matching, Matching > MaxListed ? *FString::Printf(TEXT(", first %d shown (use a filter)"), MaxListed) : TEXT(""));
    return Text + FString::Join(Lines, TEXT("\n"));
}

FString FUEAssistAgentTools::GetActor(const FString& Name, const FString& Filter, bool& bOutError) const
{
    AActor* Actor = UEAssist::Reflection::FindActor(EditorWorld(), Name);
    if (!Actor)
    {
        bOutError = true;
        return FString::Printf(TEXT("Actor \"%s\" not found: use list_actors."), *Name);
    }
    FString Text = FString::Printf(TEXT("%s [%s] name=%s\nLocation %s Rotation %s Scale %s\n"), *Actor->GetActorLabel(), *Actor->GetClass()->GetName(), *Actor->GetName(),
        *Vec(Actor->GetActorLocation()), *Actor->GetActorRotation().ToString(), *Actor->GetActorScale3D().ToString());
    const TArray<FString> ActorProperties = UEAssist::Reflection::DescribeProperties(Actor, 40, Filter);
    Text += TEXT("Actor properties:\n  ") + FString::Join(ActorProperties, TEXT("\n  ")) + TEXT("\n");
    TArray<UActorComponent*> Components;
    Actor->GetComponents(Components);
    for (UActorComponent* Component : Components)
    {
        if (!Component || Component->IsEditorOnly())
        {
            continue;
        }
        const TArray<FString> Properties = UEAssist::Reflection::DescribeProperties(Component, 40, Filter);
        Text += FString::Printf(TEXT("Component %s [%s]%s\n"), *Component->GetName(), *Component->GetClass()->GetName(), Component == Actor->GetRootComponent() ? TEXT(" (Root)") : TEXT(""));
        if (Properties.Num() > 0)
        {
            Text += TEXT("  ") + FString::Join(Properties, TEXT("\n  ")) + TEXT("\n");
        }
    }
    return Text;
}

FString FUEAssistAgentTools::ListAssets(const FString& Path, const FString& ClassFilter, bool& bOutError) const
{
    const FString Root = Path.IsEmpty() ? FString(TEXT("/Game")) : Path;
    if (!Root.StartsWith(TEXT("/")))
    {
        bOutError = true;
        return TEXT("The path must be a content path such as /Game/Props.");
    }
    TArray<FAssetData> Assets;
    FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get().GetAssetsByPath(FName(*Root), Assets, true);
    TArray<FString> Lines;
    int32 Matching = 0;
    for (const FAssetData& Asset : Assets)
    {
        const FString Class = Asset.AssetClassPath.GetAssetName().ToString();
        if (!ClassFilter.IsEmpty() && !Class.Contains(ClassFilter))
        {
            continue;
        }
        if (++Matching <= MaxListed)
        {
            Lines.Add(FString::Printf(TEXT("%s [%s]"), *Asset.GetObjectPathString(), *Class));
        }
    }
    return FString::Printf(TEXT("%d asset(s) under %s%s.\n"), Matching, *Root, Matching > MaxListed ? TEXT(" (first ones shown)") : TEXT("")) + FString::Join(Lines, TEXT("\n"));
}

FString FUEAssistAgentTools::ResolveReadablePath(const FString& RelativePath, FString& OutError)
{
    const FString ProjectDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
    FString Relative = RelativePath.TrimStartAndEnd().Replace(TEXT("\\"), TEXT("/"));
    while (Relative.StartsWith(TEXT("./")) || Relative.StartsWith(TEXT("/")))
    {
        Relative.RightChopInline(Relative.StartsWith(TEXT("./")) ? 2 : 1);
    }
    if (Relative.Contains(TEXT("..")) || Relative.Contains(TEXT(":")))
    {
        OutError = TEXT("Only paths inside the project are allowed (no .., no drive letter).");
        return FString();
    }
    if (IsBuildOutput(Relative + TEXT("/")))
    {
        OutError = TEXT("Build output and saved data (Binaries, Intermediate, Saved...) are not readable.");
        return FString();
    }
    const FString Full = FPaths::ConvertRelativePathToFull(FPaths::Combine(ProjectDir, Relative));
    if (!FPaths::IsUnderDirectory(Full, ProjectDir))
    {
        OutError = TEXT("Outside the project folder.");
        return FString();
    }
    return Full;
}

FString FUEAssistAgentTools::ReadFile(const FString& Path, bool& bOutError) const
{
    FString Error;
    const FString Full = ResolveReadablePath(Path, Error);
    if (Full.IsEmpty() || !FPaths::FileExists(Full))
    {
        bOutError = true;
        return Error.IsEmpty() ? FString::Printf(TEXT("File %s not found: use list_files."), *Path) : Error;
    }
    FUEAssistAttachment File;
    if (!UEAssist::Attachments::Load(Full, File, Error) || File.Kind != EUEAssistAttachmentKind::Text)
    {
        bOutError = true;
        return Error.IsEmpty() ? FString(TEXT("Not a text file.")) : Error;
    }
    return UEAssist::Agent::Fit(File.Text, MaxFileChars);
}

FString FUEAssistAgentTools::ListFiles(const FString& Dir, bool& bOutError) const
{
    FString Error;
    const FString Full = ResolveReadablePath(Dir.IsEmpty() ? FString(TEXT("Source")) : Dir, Error);
    if (Full.IsEmpty() || !FPaths::DirectoryExists(Full))
    {
        bOutError = true;
        return Error.IsEmpty() ? FString::Printf(TEXT("Folder %s not found."), *Dir) : Error;
    }
    const FString ProjectDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
    TArray<FString> Files;
    IFileManager::Get().FindFilesRecursive(Files, *Full, TEXT("*.*"), true, false);
    TArray<FString> Lines;
    for (FString File : Files)
    {
        FPaths::MakePathRelativeTo(File, *ProjectDir);
        if (!IsBuildOutput(File) && Lines.Num() < MaxListed * 2)
        {
            Lines.Add(File);
        }
    }
    return FString::Printf(TEXT("%d file(s).\n"), Files.Num()) + FString::Join(Lines, TEXT("\n"));
}

// --- Write tools ----------------------------------------------------------------------------------------------------

FString FUEAssistAgentTools::SetProperty(const FString& ActorName, const FString& Property, const FString& Value, bool& bOutError, FUEAssistVerification& OutCheck)
{
    bOutError = true;
    FString Reason;
    if (!CanWriteLevel(Reason))
    {
        return Reason;
    }
    AActor* Actor = UEAssist::Reflection::FindActor(EditorWorld(), ActorName);
    UEAssist::Reflection::FPropertyTarget Target;
    if (!Actor)
    {
        return FString::Printf(TEXT("Actor \"%s\" not found: use list_actors."), *ActorName);
    }
    if (!UEAssist::Reflection::ResolveActorProperty(Actor, Property, Target, Reason))
    {
        return Reason + TEXT(" Use get_actor to see the editable properties.");
    }
    const FString Before = UEAssist::Reflection::GetValueText(Target);
    if (!ConfirmWrite(TEXT("Modifier une propriété"), FString::Printf(TEXT("%s : %s\n%s\n-> %s"), *Actor->GetActorLabel(), *Property, *Before, *Value), false))
    {
        return TEXT("Refused by the user.");
    }
    const FScopedTransaction Transaction(FText::FromString(FString::Printf(TEXT("UE Assist : %s.%s"), *Actor->GetActorLabel(), *Property)));
    if (!UEAssist::Reflection::SetValueText(Target, Value, Reason))
    {
        return Reason;
    }
    bOutError = false;
    // Read back through the actor: a construction script may have replaced the component that was written.
    UEAssist::Reflection::FPropertyTarget After;
    FString Unused;
    const bool bReadable = IsValid(Actor) && UEAssist::Reflection::ResolveActorProperty(Actor, Property, After, Unused);
    OutCheck = bReadable ? UEAssist::Verify::CheckProperty(After, Property, Value, Before)
        : UEAssist::Verify::NotVerifiable(FString::Printf(TEXT("%s introuvable après l'écriture."), *Property));
    return FString::Printf(TEXT("%s.%s: %s -> %s"), *Actor->GetActorLabel(), *Property, *Before.Left(300), *UEAssist::Reflection::GetValueText(bReadable ? After : Target).Left(300));
}

FString FUEAssistAgentTools::TransformActor(const FJsonObject& Args, bool& bOutError, FUEAssistVerification& OutCheck)
{
    bOutError = true;
    FString Reason;
    if (!CanWriteLevel(Reason))
    {
        return Reason;
    }
    FString Name, Location, Rotation, Scale;
    Args.TryGetStringField(TEXT("actor"), Name);
    Args.TryGetStringField(TEXT("location"), Location);
    Args.TryGetStringField(TEXT("rotation"), Rotation);
    Args.TryGetStringField(TEXT("scale"), Scale);
    AActor* Actor = UEAssist::Reflection::FindActor(EditorWorld(), Name);
    if (!Actor)
    {
        return FString::Printf(TEXT("Actor \"%s\" not found: use list_actors."), *Name);
    }
    FVector NewLocation = Actor->GetActorLocation();
    FRotator NewRotation = Actor->GetActorRotation();
    FVector NewScale = Actor->GetActorScale3D();
    double A, B, C;
    if (!Location.TrimStartAndEnd().IsEmpty())
    {
        if (!ParseTriple(Location, A, B, C)) { return TEXT("location must be \"x y z\" (cm) or \"\"."); }
        NewLocation = FVector(A, B, C);
    }
    if (!Rotation.TrimStartAndEnd().IsEmpty())
    {
        if (!ParseTriple(Rotation, A, B, C)) { return TEXT("rotation must be \"pitch yaw roll\" (degrees) or \"\"."); }
        NewRotation = FRotator(A, B, C);
    }
    if (!Scale.TrimStartAndEnd().IsEmpty())
    {
        if (!ParseTriple(Scale, A, B, C) || A <= 0.0 || B <= 0.0 || C <= 0.0) { return TEXT("scale must be three positive numbers or \"\"."); }
        NewScale = FVector(A, B, C);
    }
    if (!ConfirmWrite(TEXT("Déplacer un acteur"), FString::Printf(TEXT("%s\nPosition %s -> %s\nRotation %s -> %s\nÉchelle %s -> %s"), *Actor->GetActorLabel(),
        *Vec(Actor->GetActorLocation()), *Vec(NewLocation), *Actor->GetActorRotation().ToString(), *NewRotation.ToString(), *Actor->GetActorScale3D().ToString(), *NewScale.ToString()), false))
    {
        return TEXT("Refused by the user.");
    }
    const FScopedTransaction Transaction(FText::FromString(TEXT("UE Assist : transformer ") + Actor->GetActorLabel()));
    Actor->Modify();
    Actor->SetActorLocationAndRotation(NewLocation, NewRotation);
    Actor->SetActorScale3D(NewScale);
    Actor->PostEditMove(true);
    bOutError = false;
    // The line above repeats the request; the verdict says what the actor holds (quaternion angle for rotations).
    OutCheck = UEAssist::Verify::CheckTransform(NewLocation, NewRotation, NewScale, Actor->GetActorLocation(), Actor->GetActorRotation(), Actor->GetActorScale3D(),
        Actor->GetRootComponent() != nullptr);
    return FString::Printf(TEXT("%s now at %s, rotation %s, scale %s."), *Actor->GetActorLabel(), *Vec(NewLocation), *NewRotation.ToString(), *NewScale.ToString());
}

FString FUEAssistAgentTools::DeleteActor(const FString& ActorName, bool& bOutError, FUEAssistVerification& OutCheck)
{
    bOutError = true;
    FString Reason;
    if (!GetDefault<UUEAssistProjectSettings>()->bAllowDeletion)
    {
        return TEXT("Deletions are forbidden by the project rules.");
    }
    if (!CanWriteLevel(Reason))
    {
        return Reason;
    }
    AActor* Actor = UEAssist::Reflection::FindActor(EditorWorld(), ActorName);
    if (!Actor)
    {
        return FString::Printf(TEXT("Actor \"%s\" not found."), *ActorName);
    }
    const FString Label = Actor->GetActorLabel();
    if (!ConfirmWrite(TEXT("Supprimer un acteur"), FString::Printf(TEXT("Supprimer %s [%s] ?"), *Label, *Actor->GetClass()->GetName()), true))
    {
        return TEXT("Refused by the user.");
    }
    const FScopedTransaction Transaction(FText::FromString(TEXT("UE Assist : supprimer ") + Label));
    // Taken before the deletion: labels are not unique, the actor itself is checked afterwards.
    const TWeakObjectPtr<AActor> Deleted(Actor);
    const ULevel* Level = Actor->GetLevel();
    if (!EditorWorld()->EditorDestroyActor(Actor, true))
    {
        return TEXT("Unreal could not delete this actor.");
    }
    bOutError = false;
    OutCheck = UEAssist::Verify::CheckDeleted(Deleted, Level, Label);
    return FString::Printf(TEXT("%s deleted (Ctrl+Z to undo)."), *Label);
}

FString FUEAssistAgentTools::RunPython(const FString& Summary, const FString& Script, bool& bOutError)
{
    bOutError = true;
    if (!GetDefault<UUEAssistProjectSettings>()->bAllowPythonScripts)
    {
        return TEXT("Python scripts are forbidden by the project rules.");
    }
    if (!UEAssist::Python::IsAvailable())
    {
        return TEXT("The Python Editor Script Plugin is not enabled.");
    }
    if (Script.TrimStartAndEnd().IsEmpty())
    {
        return TEXT("Empty script.");
    }
    const TArray<FString> Risky = UEAssist::Python::FindRiskyPatterns(Script);
    const FString Detail = FString::Printf(TEXT("%s\n%s\n```python\n%s\n```"), *Summary,
        Risky.Num() > 0 ? *(TEXT("ATTENTION : ") + FString::Join(Risky, TEXT(", "))) : TEXT(""), *Script);
    if (!ConfirmWrite(TEXT("Exécuter un script Python"), Detail, true))
    {
        return TEXT("Refused by the user.");
    }
    const FUEAssistPythonResult Result = UEAssist::Python::Run(Script, TEXT("UE Assist : script de l'agent"));
    bOutError = !Result.bSuccess;
    return Result.bSuccess ? FString(TEXT("Script ran. Output:\n")) + UEAssist::Agent::Fit(Result.Output, 6000)
        : FString(TEXT("Script failed:\n")) + UEAssist::Agent::Fit(Result.Error + TEXT("\n") + Result.Output, 6000);
}

bool FUEAssistAgentTools::IsBlockedConsoleCommand(const FString& Command)
{
    const FString Lower = Command.TrimStartAndEnd().ToLower();
    for (const TCHAR* Blocked : { TEXT("quit"), TEXT("exit"), TEXT("crash"), TEXT("debug "), TEXT("forcegc"), TEXT("obj "), TEXT("open "), TEXT("travel"), TEXT("servertravel"), TEXT("shutdown"), TEXT("transaction") })
    {
        if (Lower == FString(Blocked).TrimEnd() || Lower.StartsWith(Blocked))
        {
            return true;
        }
    }
    return Lower.IsEmpty() || Lower.Contains(TEXT("&&")) || Lower.Contains(TEXT("|"));
}

FString FUEAssistAgentTools::RunConsole(const FString& Command, bool& bOutError, FUEAssistVerification& OutCheck)
{
    bOutError = true;
    if (IsBlockedConsoleCommand(Command))
    {
        return TEXT("This console command is not allowed for the agent (exit, crash, map travel, object debugging, undo history, chaining).");
    }
    if (!GEditor || !EditorWorld())
    {
        return TEXT("No editor world.");
    }
    if (!ConfirmWrite(TEXT("Commande console"), Command, true))
    {
        return TEXT("Refused by the user.");
    }
    FStringOutputDevice Output;
    const bool bHandled = GEditor->Exec(EditorWorld(), *Command, Output);
    bOutError = !bHandled;
    if (bHandled)
    {
        // A console variable assignment is read back; any other command stays "not verifiable" (Execute says so).
        OutCheck = UEAssist::Verify::CheckConsoleVariable(Command);
    }
    return bHandled ? FString(TEXT("Command run. ")) + UEAssist::Agent::Fit(Output, 3000) : FString(TEXT("Unknown or rejected command."));
}

FString FUEAssistAgentTools::RunRegistryTool(const FString& Tool, const TSharedPtr<FJsonObject>& Args, bool& bOutError, FUEAssistVerification& OutCheck)
{
    FUEAssistActionPlan Plan;
    Plan.Summary = FString::Printf(TEXT("Agent : %s"), *Tool);
    FUEAssistAction Action;
    Action.Tool = Tool;
    Action.Args = Args.IsValid() ? Args : MakeShared<FJsonObject>();
    Plan.Actions.Add(Action);
    // Level state before the plan, for the read-back of write tools (reads have nothing to compare).
    const FUEAssistAgentToolSpec* Spec = Find(Tool);
    const bool bCheck = Spec && Spec->bWrites;
    const FUEAssistLevelProbe Before = bCheck ? ReadLevelProbe() : FUEAssistLevelProbe();
    // Validation, permissions, confirmation and the undo transaction are those of the action plans.
    const FUEAssistToolResult Result = Registry->ApplyPlan(Plan, true);
    bOutError = !Result.bSuccess;
    if (bCheck && Result.bSuccess)
    {
        // A creation tool must add exactly its actor cost: the count the plan validation charged for it.
        const FUEAssistToolDef* Def = Registry->FindTool(Tool);
        const int32 Expected = (Def && Def->Permission == EUEAssistPermission::Create && Def->ActorCost) ? Def->ActorCost(*Action.Args) : 0;
        OutCheck = UEAssist::Verify::CheckLevelTool(Tool, Expected, Before, ReadLevelProbe());
    }
    return Result.bCancelled ? FString(TEXT("Refused by the user.")) : Result.Message;
}

FUEAssistLevelProbe FUEAssistAgentTools::ReadLevelProbe() const
{
    UWorld* World = EditorWorld();
    FUEAssistLevelProbe Probe = UEAssist::Verify::ProbeLevel(World ? World->GetCurrentLevel() : nullptr);
    FString Reason;
    Probe.bWritable = CanWriteLevel(Reason);
    return Probe;
}

#undef LOCTEXT_NAMESPACE
