#include "Tools/UEAssistToolRegistry.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Core/UEAssistJson.h"
#include "Core/UEAssistPlacement.h"
#include "Editor.h"
#include "UEAssistSettings.h"
#include "Engine/DirectionalLight.h"
#include "Engine/ExponentialHeightFog.h"
#include "Engine/Selection.h"
#include "Engine/SkyLight.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/Blueprint.h"
#include "Engine/World.h"
#include "FileHelpers.h"
#include "Kismet2/CompilerResultsLog.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Math/RandomStream.h"
#include "Misc/PackageName.h"
#include "Runtime/UEAssistConfirm.h"
#include "Runtime/UEAssistRunLogger.h"
#include "ScopedTransaction.h"

#define LOCTEXT_NAMESPACE "UEAssistTools"

struct FUEAssistActionContext
{
    UWorld* World = nullptr;
    ULevel* Level = nullptr;
    int32 CreatedActors = 0;
    bool bFailed = false;
    bool bSaveRequested = false;
    bool bCompileBlueprintsRequested = false;
};

namespace
{
    const FName AITag(TEXT("UE_ASSIST"));

    UStaticMesh* LoadShape(const FString& Shape)
    {
        const TCHAR* Path = TEXT("/Engine/BasicShapes/Cube.Cube");
        if (Shape == TEXT("sphere")) { Path = TEXT("/Engine/BasicShapes/Sphere.Sphere"); }
        else if (Shape == TEXT("cylinder")) { Path = TEXT("/Engine/BasicShapes/Cylinder.Cylinder"); }
        else if (Shape == TEXT("cone")) { Path = TEXT("/Engine/BasicShapes/Cone.Cone"); }
        else if (Shape == TEXT("plane")) { Path = TEXT("/Engine/BasicShapes/Plane.Plane"); }
        return LoadObject<UStaticMesh>(nullptr, Path);
    }

    void TagActor(AActor* Actor, const FString& Label, const FString& Folder)
    {
        Actor->SetActorLabel(Label);
        Actor->SetFolderPath(FName(*Folder));
        Actor->Tags.AddUnique(AITag);
    }

    template<typename TActor>
    TActor* SpawnActor(FUEAssistActionContext& Context, const FTransform& Transform)
    {
        TActor* Actor = Cast<TActor>(GEditor->AddActor(Context.Level, TActor::StaticClass(), Transform, true, RF_Transactional, false));
        if (Actor)
        {
            ++Context.CreatedActors;
        }
        else
        {
            Context.bFailed = true;
        }
        return Actor;
    }

    AStaticMeshActor* SpawnMesh(FUEAssistActionContext& Context, UStaticMesh* Mesh, const FVector& Location, const FVector& Scale, const FString& Label, const FString& Folder)
    {
        AStaticMeshActor* Actor = SpawnActor<AStaticMeshActor>(Context, FTransform(FRotator::ZeroRotator, Location, Scale));
        if (Actor)
        {
            Actor->GetStaticMeshComponent()->SetStaticMesh(Mesh);
            TagActor(Actor, Label, Folder);
        }
        return Actor;
    }

    double Num(const FJsonObject& Args, const TCHAR* Field)
    {
        double Value = 0.0;
        Args.TryGetNumberField(Field, Value);
        return Value;
    }

    FString Str(const FJsonObject& Args, const TCHAR* Field)
    {
        FString Value;
        Args.TryGetStringField(Field, Value);
        return Value.ToLower();
    }

    FUEAssistToolParam Param(const TCHAR* Name, const TCHAR* Type, const TCHAR* Description, double Min = 0.0, double Max = 0.0, TArray<FString> Enum = {})
    {
        FUEAssistToolParam P;
        P.Name = Name;
        P.Type = Type;
        P.Description = Description;
        P.Min = Min;
        P.Max = Max;
        P.Enum = MoveTemp(Enum);
        return P;
    }

    const TArray<FString> Shapes = { TEXT("cube"), TEXT("sphere"), TEXT("cylinder"), TEXT("cone") };

    FString ShapesTo(const FString& Shape, int32 Placed, int32 Requested)
    {
        return Placed == Requested
            ? FString::Printf(TEXT("%d %s placé(s)."), Placed, *Shape)
            : FString::Printf(TEXT("%d/%d %s placé(s)."), Placed, Requested, *Shape);
    }

}

bool FUEAssistToolRegistry::IsAIActor(const AActor* Actor)
{
    if (!IsValid(Actor))
    {
        return false;
    }
    if (Actor->Tags.Contains(AITag))
    {
        return true;
    }
    // Exactly the plugin's folder (or a subfolder), never a user folder that merely starts the same way.
    const FString Folder = Actor->GetFolderPath().ToString();
    return Folder == TEXT("UE_ASSIST") || Folder.StartsWith(TEXT("UE_ASSIST/"));
}

FUEAssistToolRegistry::FUEAssistToolRegistry()
{
    RegisterBuiltInTools();
}

void FUEAssistToolRegistry::RegisterBuiltInTools()
{
    {
        FUEAssistToolDef Tool;
        Tool.Name = TEXT("place_grid");
        Tool.Description = TEXT("Place basic shapes on a regular grid centred on (center_x, center_y).");
        Tool.Permission = EUEAssistPermission::Create;
        Tool.Params = {
            Param(TEXT("shape"), TEXT("string"), TEXT("Mesh shape."), 0, 0, Shapes),
            Param(TEXT("rows"), TEXT("integer"), TEXT("Number of rows."), 1, 20),
            Param(TEXT("cols"), TEXT("integer"), TEXT("Number of columns."), 1, 20),
            Param(TEXT("spacing"), TEXT("number"), TEXT("Distance between shapes in centimeters (2 m = 200)."), 50, 5000),
            Param(TEXT("center_x"), TEXT("number"), TEXT("Grid centre X in centimeters."), -100000, 100000),
            Param(TEXT("center_y"), TEXT("number"), TEXT("Grid centre Y in centimeters."), -100000, 100000),
            Param(TEXT("scale"), TEXT("number"), TEXT("Uniform scale (1 = 1 m shape)."), 0.1, 20)
        };
        Tool.Example = TEXT("{\"tool\":\"place_grid\",\"args\":{\"shape\":\"cube\",\"rows\":2,\"cols\":5,\"spacing\":250,\"center_x\":0,\"center_y\":0,\"scale\":1}}");
        Tool.ActorCost = [](const FJsonObject& Args) { return FMath::RoundToInt32(Num(Args, TEXT("rows")) * Num(Args, TEXT("cols"))); };
        Tool.Execute = [](const FJsonObject& Args, FUEAssistActionContext& Context)
        {
            const FString Shape = Str(Args, TEXT("shape"));
            UStaticMesh* Mesh = LoadShape(Shape);
            if (!Mesh)
            {
                Context.bFailed = true;
                return FString(TEXT("maillage de base introuvable."));
            }
            const double Scale = Num(Args, TEXT("scale"));
            const FVector2D Center(Num(Args, TEXT("center_x")), Num(Args, TEXT("center_y")));
            const TArray<FVector2D> Points = UEAssist::Placement::Grid(FMath::RoundToInt32(Num(Args, TEXT("rows"))), FMath::RoundToInt32(Num(Args, TEXT("cols"))), Num(Args, TEXT("spacing")));
            int32 Placed = 0;
            for (int32 Index = 0; Index < Points.Num(); ++Index)
            {
                const FVector Location(Center.X + Points[Index].X, Center.Y + Points[Index].Y, 50.0 * Scale);
                if (SpawnMesh(Context, Mesh, Location, FVector(Scale), FString::Printf(TEXT("AI_Grid_%s_%02d"), *Shape, Index + 1), TEXT("UE_ASSIST/Grid")))
                {
                    ++Placed;
                }
            }
            return ShapesTo(Shape, Placed, Points.Num());
        };
        Tools.Add(Tool);
    }

    {
        FUEAssistToolDef Tool;
        Tool.Name = TEXT("scatter_shapes");
        Tool.Description = TEXT("Scatter basic shapes naturally in a disc (deterministic Poisson-disk placement: same seed, same result). Use it for rocks, props or forests blocking.");
        Tool.Permission = EUEAssistPermission::Create;
        Tool.Params = {
            Param(TEXT("shape"), TEXT("string"), TEXT("Mesh shape."), 0, 0, Shapes),
            Param(TEXT("count"), TEXT("integer"), TEXT("Number of shapes wanted."), 1, 500),
            Param(TEXT("center_x"), TEXT("number"), TEXT("Disc centre X in centimeters."), -100000, 100000),
            Param(TEXT("center_y"), TEXT("number"), TEXT("Disc centre Y in centimeters."), -100000, 100000),
            Param(TEXT("radius"), TEXT("number"), TEXT("Disc radius in centimeters (30 m = 3000)."), 100, 100000),
            Param(TEXT("min_spacing"), TEXT("number"), TEXT("Minimum distance between shapes in centimeters."), 0, 10000),
            Param(TEXT("seed"), TEXT("integer"), TEXT("Random seed; keep it to reproduce the layout."), 0, 1000000),
            Param(TEXT("scale_min"), TEXT("number"), TEXT("Smallest uniform scale."), 0.1, 20),
            Param(TEXT("scale_max"), TEXT("number"), TEXT("Largest uniform scale."), 0.1, 20)
        };
        Tool.Example = TEXT("{\"tool\":\"scatter_shapes\",\"args\":{\"shape\":\"sphere\",\"count\":40,\"center_x\":0,\"center_y\":0,\"radius\":3000,\"min_spacing\":200,\"seed\":7,\"scale_min\":0.5,\"scale_max\":2}}");
        Tool.ActorCost = [](const FJsonObject& Args) { return FMath::RoundToInt32(Num(Args, TEXT("count"))); };
        Tool.Execute = [](const FJsonObject& Args, FUEAssistActionContext& Context)
        {
            const FString Shape = Str(Args, TEXT("shape"));
            UStaticMesh* Mesh = LoadShape(Shape);
            if (!Mesh)
            {
                Context.bFailed = true;
                return FString(TEXT("maillage de base introuvable."));
            }
            const int32 Count = FMath::RoundToInt32(Num(Args, TEXT("count")));
            const int32 Seed = FMath::RoundToInt32(Num(Args, TEXT("seed")));
            double ScaleMin = Num(Args, TEXT("scale_min"));
            double ScaleMax = Num(Args, TEXT("scale_max"));
            if (ScaleMin > ScaleMax)
            {
                Swap(ScaleMin, ScaleMax);
            }
            const FVector2D Center(Num(Args, TEXT("center_x")), Num(Args, TEXT("center_y")));
            const TArray<FVector2D> Points = UEAssist::Placement::ScatterInDisc(Count, Num(Args, TEXT("radius")), Num(Args, TEXT("min_spacing")), Seed);
            FRandomStream ScaleStream(Seed + 1);
            int32 Placed = 0;
            for (int32 Index = 0; Index < Points.Num(); ++Index)
            {
                const double Scale = ScaleStream.FRandRange(ScaleMin, ScaleMax);
                const FVector Location(Center.X + Points[Index].X, Center.Y + Points[Index].Y, 50.0 * Scale);
                if (SpawnMesh(Context, Mesh, Location, FVector(Scale), FString::Printf(TEXT("AI_Scatter_%s_%03d"), *Shape, Index + 1), TEXT("UE_ASSIST/Scatter")))
                {
                    ++Placed;
                }
            }
            FString Message = ShapesTo(Shape, Placed, Count);
            if (Points.Num() < Count)
            {
                Message += TEXT(" Espacement minimal trop grand pour le rayon : moins de formes placées.");
            }
            return Message;
        };
        Tools.Add(Tool);
    }

    {
        FUEAssistToolDef Tool;
        Tool.Name = TEXT("create_floor");
        Tool.Description = TEXT("Create a flat floor plane centred on the world origin.");
        Tool.Permission = EUEAssistPermission::Create;
        Tool.Params = {
            Param(TEXT("size_x"), TEXT("number"), TEXT("Floor size along X in centimeters (20 m = 2000)."), 100, 200000),
            Param(TEXT("size_y"), TEXT("number"), TEXT("Floor size along Y in centimeters (20 m = 2000)."), 100, 200000)
        };
        Tool.Example = TEXT("{\"tool\":\"create_floor\",\"args\":{\"size_x\":10000,\"size_y\":10000}}");
        Tool.ActorCost = [](const FJsonObject&) { return 1; };
        Tool.Execute = [](const FJsonObject& Args, FUEAssistActionContext& Context)
        {
            UStaticMesh* Mesh = LoadShape(TEXT("plane"));
            if (!Mesh)
            {
                Context.bFailed = true;
                return FString(TEXT("maillage Plane introuvable."));
            }
            const FVector Scale(Num(Args, TEXT("size_x")) / 100.0, Num(Args, TEXT("size_y")) / 100.0, 1.0);
            return SpawnMesh(Context, Mesh, FVector::ZeroVector, Scale, TEXT("AI_Floor"), TEXT("UE_ASSIST/Floor"))
                ? FString::Printf(TEXT("sol de %.0f x %.0f m créé."), Scale.X, Scale.Y)
                : FString(TEXT("création du sol impossible."));
        };
        Tools.Add(Tool);
    }

    {
        FUEAssistToolDef Tool;
        Tool.Name = TEXT("setup_lighting");
        Tool.Description = TEXT("Create a lighting preset: directional sun, sky light and exponential height fog.");
        Tool.Permission = EUEAssistPermission::Create;
        Tool.Params = { Param(TEXT("preset"), TEXT("string"), TEXT("Lighting mood."), 0, 0, { TEXT("day"), TEXT("sunset"), TEXT("night") }) };
        Tool.Example = TEXT("{\"tool\":\"setup_lighting\",\"args\":{\"preset\":\"sunset\"}}");
        Tool.ActorCost = [](const FJsonObject&) { return 3; };
        Tool.Execute = [](const FJsonObject& Args, FUEAssistActionContext& Context)
        {
            const FString Preset = Str(Args, TEXT("preset"));
            FRotator SunRotation(-50.0, -30.0, 0.0);
            float SunIntensity = 10.0f;
            FLinearColor SunColor = FLinearColor::White;
            float SkyIntensity = 1.0f;
            float FogDensity = 0.02f;
            if (Preset == TEXT("sunset"))
            {
                SunRotation = FRotator(-8.0, -60.0, 0.0);
                SunIntensity = 4.0f;
                SunColor = FLinearColor(1.0f, 0.6f, 0.35f);
                SkyIntensity = 0.6f;
                FogDensity = 0.035f;
            }
            else if (Preset == TEXT("night"))
            {
                SunRotation = FRotator(-40.0, 20.0, 0.0);
                SunIntensity = 0.3f;
                SunColor = FLinearColor(0.55f, 0.65f, 1.0f);
                SkyIntensity = 0.15f;
                FogDensity = 0.05f;
            }

            int32 Created = 0;
            if (ADirectionalLight* Sun = SpawnActor<ADirectionalLight>(Context, FTransform(SunRotation, FVector::ZeroVector)))
            {
                Sun->GetLightComponent()->SetIntensity(SunIntensity);
                Sun->GetLightComponent()->SetLightColor(SunColor);
                TagActor(Sun, TEXT("AI_Sun_") + Preset, TEXT("UE_ASSIST/Lighting"));
                ++Created;
            }
            if (ASkyLight* Sky = SpawnActor<ASkyLight>(Context, FTransform::Identity))
            {
                Sky->GetLightComponent()->SetIntensity(SkyIntensity);
                TagActor(Sky, TEXT("AI_SkyLight"), TEXT("UE_ASSIST/Lighting"));
                ++Created;
            }
            if (AExponentialHeightFog* Fog = SpawnActor<AExponentialHeightFog>(Context, FTransform::Identity))
            {
                Fog->GetComponent()->SetFogDensity(FogDensity);
                TagActor(Fog, TEXT("AI_Fog"), TEXT("UE_ASSIST/Lighting"));
                ++Created;
            }
            return FString::Printf(TEXT("éclairage « %s » : %d/3 acteurs."), *Preset, Created);
        };
        Tools.Add(Tool);
    }

    {
        FUEAssistToolDef Tool;
        Tool.Name = TEXT("run_smoke_test");
        Tool.Description = TEXT("Sandbox check: 10 cubes on a grid, a directional light and a fog.");
        Tool.Permission = EUEAssistPermission::Create;
        Tool.Example = TEXT("{\"tool\":\"run_smoke_test\",\"args\":{}}");
        Tool.ActorCost = [](const FJsonObject&) { return 12; };
        Tool.Execute = [](const FJsonObject&, FUEAssistActionContext& Context)
        {
            UStaticMesh* Cube = LoadShape(TEXT("cube"));
            if (!Cube)
            {
                Context.bFailed = true;
                return FString(TEXT("/Engine/BasicShapes/Cube introuvable."));
            }
            int32 Cubes = 0;
            for (int32 Index = 0; Index < 10; ++Index)
            {
                const FVector Location((Index % 5) * 250.0, (Index / 5) * 300.0, 50.0);
                const double Scale = 1.0 + (Index % 3) * 0.25;
                if (SpawnMesh(Context, Cube, Location, FVector(Scale), FString::Printf(TEXT("AI_Sandbox_Cube_%02d"), Index + 1), TEXT("UE_ASSIST/Sandbox")))
                {
                    ++Cubes;
                }
            }
            ADirectionalLight* Sun = SpawnActor<ADirectionalLight>(Context, FTransform(FRotator(-45.0, -25.0, 0.0), FVector::ZeroVector));
            if (Sun)
            {
                TagActor(Sun, TEXT("AI_Sandbox_DirectionalLight"), TEXT("UE_ASSIST/Sandbox"));
            }
            AExponentialHeightFog* Fog = SpawnActor<AExponentialHeightFog>(Context, FTransform::Identity);
            if (Fog)
            {
                TagActor(Fog, TEXT("AI_Sandbox_Fog"), TEXT("UE_ASSIST/Sandbox"));
            }
            return FString::Printf(TEXT("%d/10 cubes, lumière directionnelle %s, brouillard %s."), Cubes, Sun ? TEXT("oui") : TEXT("non"), Fog ? TEXT("oui") : TEXT("non"));
        };
        Tools.Add(Tool);
    }

    {
        FUEAssistToolDef Tool;
        Tool.Name = TEXT("clear_ai_actors");
        Tool.Description = TEXT("Delete every actor created by UE Assist in the current level (tag or folder UE_ASSIST). Always asks the user.");
        Tool.Permission = EUEAssistPermission::Destroy;
        Tool.Example = TEXT("{\"tool\":\"clear_ai_actors\",\"args\":{}}");
        Tool.ActorCost = [](const FJsonObject&) { return 0; };
        Tool.Execute = [](const FJsonObject&, FUEAssistActionContext& Context)
        {
            TArray<AActor*> ToDelete;
            for (AActor* Actor : Context.Level->Actors)
            {
                if (FUEAssistToolRegistry::IsAIActor(Actor))
                {
                    ToDelete.Add(Actor);
                }
            }
            int32 Deleted = 0;
            for (AActor* Actor : ToDelete)
            {
                if (Context.World->EditorDestroyActor(Actor, true))
                {
                    ++Deleted;
                }
            }
            return FString::Printf(TEXT("%d acteur(s) IA supprimé(s)."), Deleted);
        };
        Tools.Add(Tool);
    }

    {
        FUEAssistToolDef Tool;
        Tool.Name = TEXT("save_current_level");
        Tool.Description = TEXT("Save the current level (runs after all other actions).");
        Tool.Permission = EUEAssistPermission::Modify;
        Tool.Example = TEXT("{\"tool\":\"save_current_level\",\"args\":{}}");
        Tool.ActorCost = [](const FJsonObject&) { return 0; };
        Tool.Execute = [](const FJsonObject&, FUEAssistActionContext& Context)
        {
            Context.bSaveRequested = true;
            return FString(TEXT("sauvegarde après la transaction."));
        };
        Tools.Add(Tool);
    }

    {
        FUEAssistToolDef Tool;
        Tool.Name = TEXT("create_sandbox_level");
        Tool.Description = TEXT("Create and open a new empty level inside the first allowed root (Maps/AI_Sandbox_<date>). Must be the FIRST action; use it when the current level is outside the allowed roots.");
        Tool.Permission = EUEAssistPermission::Create;
        Tool.Example = TEXT("{\"tool\":\"create_sandbox_level\",\"args\":{}}");
        Tool.ActorCost = [](const FJsonObject&) { return 0; };
        // The level is created by ApplyPlan before the transaction (a level switch cannot be undone).
        Tool.Execute = [](const FJsonObject&, FUEAssistActionContext& Context)
        {
            return FString::Printf(TEXT("niveau %s prêt."), Context.Level ? *Context.Level->GetOutermost()->GetName() : TEXT("?"));
        };
        Tools.Add(Tool);
    }

    {
        FUEAssistToolDef Tool;
        Tool.Name = TEXT("compile_blueprints");
        Tool.Description = TEXT("Compile the project Blueprints (up to 300, runs after the other actions) and report the ones with errors.");
        Tool.Permission = EUEAssistPermission::Compile;
        Tool.Example = TEXT("{\"tool\":\"compile_blueprints\",\"args\":{}}");
        Tool.ActorCost = [](const FJsonObject&) { return 0; };
        Tool.Execute = [](const FJsonObject&, FUEAssistActionContext& Context)
        {
            Context.bCompileBlueprintsRequested = true;
            return FString(TEXT("compilation après la transaction."));
        };
        Tools.Add(Tool);
    }

    {
        FUEAssistToolDef Tool;
        Tool.Name = TEXT("get_current_map_info");
        Tool.Description = TEXT("Read the current level name and actor count (sent automatically as context).");
        Tool.Permission = EUEAssistPermission::Read;
        Tool.bPlannable = false;
        Tools.Add(Tool);
    }

    {
        FUEAssistToolDef Tool;
        Tool.Name = TEXT("get_selected_actors_info");
        Tool.Description = TEXT("Read the selected actors (sent automatically as context).");
        Tool.Permission = EUEAssistPermission::Read;
        Tool.bPlannable = false;
        Tools.Add(Tool);
    }
}

const FUEAssistToolDef* FUEAssistToolRegistry::FindTool(const FString& Name) const
{
    return Tools.FindByPredicate([&Name](const FUEAssistToolDef& Tool) { return Tool.Name == Name; });
}

FString FUEAssistToolRegistry::PermissionName(EUEAssistPermission Permission)
{
    switch (Permission)
    {
    case EUEAssistPermission::Create: return TEXT("create");
    case EUEAssistPermission::Modify: return TEXT("modify");
    case EUEAssistPermission::Compile: return TEXT("compile");
    case EUEAssistPermission::Destroy: return TEXT("destroy");
    case EUEAssistPermission::ProjectCritical: return TEXT("project_critical");
    default: return TEXT("read");
    }
}

FString FUEAssistToolRegistry::GetToolManifestJson() const
{
    TArray<TSharedPtr<FJsonValue>> Items;
    for (const FUEAssistToolDef& Tool : Tools)
    {
        TSharedRef<FJsonObject> Item = MakeShared<FJsonObject>();
        Item->SetStringField(TEXT("name"), Tool.Name);
        Item->SetStringField(TEXT("description"), Tool.Description);
        Item->SetStringField(TEXT("permission"), PermissionName(Tool.Permission));
        Item->SetBoolField(TEXT("plannable"), Tool.bPlannable);
        TArray<TSharedPtr<FJsonValue>> Params;
        for (const FUEAssistToolParam& P : Tool.Params)
        {
            Params.Add(MakeShared<FJsonValueString>(P.Name + TEXT(":") + P.Type));
        }
        Item->SetArrayField(TEXT("params"), Params);
        Items.Add(MakeShared<FJsonValueObject>(Item));
    }
    TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
    Root->SetArrayField(TEXT("tools"), Items);
    return UEAssist::Json::Serialize(Root);
}

TSharedRef<FJsonObject> FUEAssistToolRegistry::BuildArgsSchema(const FUEAssistToolDef& Tool, bool bWithRanges)
{
    TSharedRef<FJsonObject> ArgProperties = MakeShared<FJsonObject>();
    TArray<TSharedPtr<FJsonValue>> Required;
    for (const FUEAssistToolParam& P : Tool.Params)
    {
        TSharedRef<FJsonObject> Property = MakeShared<FJsonObject>();
        Property->SetStringField(TEXT("type"), P.Type);
        Property->SetStringField(TEXT("description"), P.Description);
        if (P.Enum.Num() > 0)
        {
            TArray<TSharedPtr<FJsonValue>> Values;
            for (const FString& Value : P.Enum)
            {
                Values.Add(MakeShared<FJsonValueString>(Value));
            }
            Property->SetArrayField(TEXT("enum"), Values);
        }
        if (bWithRanges && P.Max > P.Min)
        {
            Property->SetNumberField(TEXT("minimum"), P.Min);
            Property->SetNumberField(TEXT("maximum"), P.Max);
        }
        ArgProperties->SetObjectField(P.Name, Property);
        Required.Add(MakeShared<FJsonValueString>(P.Name));
    }
    TSharedRef<FJsonObject> Args = MakeShared<FJsonObject>();
    Args->SetStringField(TEXT("type"), TEXT("object"));
    Args->SetBoolField(TEXT("additionalProperties"), false);
    Args->SetObjectField(TEXT("properties"), ArgProperties);
    Args->SetArrayField(TEXT("required"), Required);
    return Args;
}

FUEAssistToolResult FUEAssistToolRegistry::ExecuteExternal(const FString& ToolName, const TSharedPtr<FJsonObject>& Args)
{
    FUEAssistToolResult Result;
    const FUEAssistToolDef* Tool = FindTool(ToolName);
    if (!Tool)
    {
        Result.Message = FString::Printf(TEXT("Outil inconnu : %s"), *ToolName);
        return Result;
    }
    if (Tool->Name == TEXT("get_current_map_info"))
    {
        return GetCurrentMapInfo();
    }
    if (Tool->Name == TEXT("get_selected_actors_info"))
    {
        return GetSelectedActorsInfo();
    }
    FUEAssistActionPlan Plan;
    Plan.Summary = FString::Printf(TEXT("Demande d'un agent externe (MCP / AI Assistant) : %s"), *Tool->Name);
    FUEAssistAction Action;
    Action.Tool = Tool->Name;
    Action.Args = Args.IsValid() ? Args : MakeShared<FJsonObject>();
    Plan.Actions.Add(Action);
    // External agents are not bound by this plugin's engine choice: their writes are always confirmed.
    Result = ApplyPlan(Plan, true);
    FUEAssistRunLogger::Append(FString::Printf(TEXT("External tool %s: success=%s"), *Tool->Name, Result.bSuccess ? TEXT("true") : TEXT("false")));
    return Result;
}

TSharedRef<FJsonObject> FUEAssistToolRegistry::BuildPlanSchema() const
{
    auto StringArray = [](const TArray<FString>& Values)
    {
        TArray<TSharedPtr<FJsonValue>> Array;
        for (const FString& Value : Values)
        {
            Array.Add(MakeShared<FJsonValueString>(Value));
        }
        return Array;
    };

    TArray<TSharedPtr<FJsonValue>> Variants;
    for (const FUEAssistToolDef& Tool : Tools)
    {
        if (!Tool.bPlannable)
        {
            continue;
        }
        // No numeric ranges here: online structured outputs reject minimum/maximum; ValidatePlan checks them.
        const TSharedRef<FJsonObject> Args = BuildArgsSchema(Tool, false);

        TSharedRef<FJsonObject> ToolName = MakeShared<FJsonObject>();
        ToolName->SetStringField(TEXT("type"), TEXT("string"));
        ToolName->SetArrayField(TEXT("enum"), StringArray({ Tool.Name }));

        TSharedRef<FJsonObject> Properties = MakeShared<FJsonObject>();
        Properties->SetObjectField(TEXT("tool"), ToolName);
        Properties->SetObjectField(TEXT("args"), Args);

        TSharedRef<FJsonObject> Variant = MakeShared<FJsonObject>();
        Variant->SetStringField(TEXT("type"), TEXT("object"));
        Variant->SetBoolField(TEXT("additionalProperties"), false);
        Variant->SetObjectField(TEXT("properties"), Properties);
        Variant->SetArrayField(TEXT("required"), StringArray({ TEXT("tool"), TEXT("args") }));
        Variants.Add(MakeShared<FJsonValueObject>(Variant));
    }

    TSharedRef<FJsonObject> Items = MakeShared<FJsonObject>();
    Items->SetArrayField(TEXT("anyOf"), Variants);
    TSharedRef<FJsonObject> Actions = MakeShared<FJsonObject>();
    Actions->SetStringField(TEXT("type"), TEXT("array"));
    Actions->SetObjectField(TEXT("items"), Items);
    TSharedRef<FJsonObject> Summary = MakeShared<FJsonObject>();
    Summary->SetStringField(TEXT("type"), TEXT("string"));

    TSharedRef<FJsonObject> RootProperties = MakeShared<FJsonObject>();
    RootProperties->SetObjectField(TEXT("summary"), Summary);
    RootProperties->SetObjectField(TEXT("actions"), Actions);
    TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
    Root->SetStringField(TEXT("type"), TEXT("object"));
    Root->SetBoolField(TEXT("additionalProperties"), false);
    Root->SetObjectField(TEXT("properties"), RootProperties);
    Root->SetArrayField(TEXT("required"), StringArray({ TEXT("summary"), TEXT("actions") }));
    return Root;
}

FString FUEAssistToolRegistry::BuildPlanInstructions() const
{
    FString Text = FString::Printf(TEXT(
        "You operate Unreal Editor for the current project through a fixed set of tools.\n"
        "Reply with one JSON object only: {\"summary\": \"...\", \"actions\": [{\"tool\": \"<name>\", \"args\": {...}}]}.\n"
        "Rules:\n"
        "- Use only the tools below, at most %d actions. Every listed argument is required.\n"
        "- Prefer one high-level tool over many small actions.\n"
        "- Distances and sizes are in CENTIMETERS: 1 m = 100, 2 m = 200, 20 m = 2000. Heights are handled by the tools.\n"
        "- If the request cannot be done with these tools, return an empty \"actions\" list and explain why in \"summary\".\n"
        "- Write \"summary\" in the user's language. The user reviews the plan before anything is applied.\n"
        "Tools:\n"), MaxActionsPerPlan);

    for (const FUEAssistToolDef& Tool : Tools)
    {
        if (!Tool.bPlannable)
        {
            continue;
        }
        Text += FString::Printf(TEXT("- %s: %s\n"), *Tool.Name, *Tool.Description);
        if (Tool.Params.Num() > 0)
        {
            TArray<FString> Parts;
            for (const FUEAssistToolParam& P : Tool.Params)
            {
                FString Part = P.Name + TEXT(" (");
                if (P.Enum.Num() > 0)
                {
                    Part += FString::Join(P.Enum, TEXT("|"));
                }
                else if (P.Max > P.Min)
                {
                    Part += FString::Printf(TEXT("%s %g..%g"), *P.Type, P.Min, P.Max);
                }
                else
                {
                    Part += P.Type;
                }
                Parts.Add(Part + TEXT(")"));
            }
            Text += TEXT("  args: ") + FString::Join(Parts, TEXT(", ")) + TEXT("\n");
        }
        Text += TEXT("  example: ") + Tool.Example + TEXT("\n");
    }
    return Text;
}

FString FUEAssistToolRegistry::DescribeLevelContext() const
{
    if (!GEditor || !GEditor->GetEditorWorldContext().World())
    {
        return TEXT("No editor world is open.");
    }
    UWorld* World = GEditor->GetEditorWorldContext().World();
    ULevel* Level = World->GetCurrentLevel();
    const FString LevelName = Level ? Level->GetOutermost()->GetName() : World->GetOutermost()->GetName();
    const UUEAssistProjectSettings* Rules = GetDefault<UUEAssistProjectSettings>();

    int32 AIActors = 0;
    if (Level)
    {
        for (AActor* Actor : Level->Actors)
        {
            if (IsValid(Actor) && Actor->Tags.Contains(AITag))
            {
                ++AIActors;
            }
        }
    }

    TArray<FString> Selected;
    if (USelection* Selection = GEditor->GetSelectedActors())
    {
        for (FSelectionIterator It(*Selection); It && Selected.Num() < 20; ++It)
        {
            if (const AActor* Actor = Cast<AActor>(*It))
            {
                Selected.Add(FString::Printf(TEXT("%s at (%.0f, %.0f, %.0f)"), *Actor->GetActorLabel(), Actor->GetActorLocation().X, Actor->GetActorLocation().Y, Actor->GetActorLocation().Z));
            }
        }
    }

    return FString::Printf(TEXT("Current level: %s (writable: %s)\nAllowed roots: %s\nActors in level: %d, created by UE Assist: %d\nSelected actors: %s\nMax actors per task: %d"),
        *LevelName,
        IsInsideAllowedRoots(LevelName, Rules->AllowedContentRoots) ? TEXT("yes") : TEXT("no, outside allowed roots"),
        *FString::Join(Rules->AllowedContentRoots, TEXT(", ")),
        Level ? Level->Actors.Num() : 0,
        AIActors,
        Selected.Num() > 0 ? *FString::Join(Selected, TEXT("; ")) : TEXT("none"),
        Rules->MaxActorsPerTask);
}

bool FUEAssistToolRegistry::ParsePlan(const FString& Text, FUEAssistActionPlan& OutPlan, FString& OutError)
{
    OutPlan = FUEAssistActionPlan();
    const FString ObjectText = UEAssist::Json::ExtractObjectText(Text);
    const TSharedPtr<FJsonObject> Root = UEAssist::Json::Parse(ObjectText);
    if (!Root.IsValid())
    {
        OutError = TEXT("La réponse du modèle n'est pas un plan JSON valide.");
        return false;
    }

    Root->TryGetStringField(TEXT("summary"), OutPlan.Summary);
    const TArray<TSharedPtr<FJsonValue>>* Actions = nullptr;
    if (!Root->TryGetArrayField(TEXT("actions"), Actions) || !Actions)
    {
        OutError = TEXT("Le plan ne contient pas de liste « actions ».");
        return false;
    }

    for (int32 Index = 0; Index < Actions->Num(); ++Index)
    {
        const TSharedPtr<FJsonValue>& Value = (*Actions)[Index];
        if (!Value.IsValid() || Value->Type != EJson::Object)
        {
            OutError = FString::Printf(TEXT("Action %d : objet attendu."), Index + 1);
            return false;
        }
        const TSharedPtr<FJsonObject> ActionObject = Value->AsObject();
        FUEAssistAction Action;
        if (!ActionObject->TryGetStringField(TEXT("tool"), Action.Tool) || Action.Tool.IsEmpty())
        {
            OutError = FString::Printf(TEXT("Action %d : champ « tool » manquant."), Index + 1);
            return false;
        }
        const TSharedPtr<FJsonObject>* Args = nullptr;
        Action.Args = (ActionObject->TryGetObjectField(TEXT("args"), Args) && Args) ? *Args : MakeShared<FJsonObject>();
        OutPlan.Actions.Add(Action);
    }
    return true;
}

bool FUEAssistToolRegistry::ValidatePlan(const FUEAssistActionPlan& Plan, FString& OutError) const
{
    if (Plan.Actions.Num() > MaxActionsPerPlan)
    {
        OutError = FString::Printf(TEXT("Le plan contient %d actions (maximum %d)."), Plan.Actions.Num(), MaxActionsPerPlan);
        return false;
    }

    const UUEAssistProjectSettings* Rules = GetDefault<UUEAssistProjectSettings>();
    int32 TotalActors = 0;
    for (int32 Index = 0; Index < Plan.Actions.Num(); ++Index)
    {
        const FUEAssistAction& Action = Plan.Actions[Index];
        const FUEAssistToolDef* Tool = FindTool(Action.Tool);
        if (!Tool || !Tool->bPlannable || !Tool->Execute)
        {
            OutError = FString::Printf(TEXT("Action %d : outil inconnu ou non autorisé « %s »."), Index + 1, *Action.Tool);
            return false;
        }
        if (Tool->Permission == EUEAssistPermission::Destroy && !Rules->bAllowDeletion)
        {
            OutError = FString::Printf(TEXT("Action %d (%s) : les suppressions sont désactivées par les règles du projet."), Index + 1, *Tool->Name);
            return false;
        }
        if (Tool->Name == TEXT("create_sandbox_level") && Index != 0)
        {
            OutError = TEXT("create_sandbox_level doit être la première action du plan.");
            return false;
        }
        static const FJsonObject EmptyArgs;
        const FJsonObject& Args = Action.Args.IsValid() ? *Action.Args : EmptyArgs;

        for (const TPair<FString, TSharedPtr<FJsonValue>>& Field : Args.Values)
        {
            if (!Tool->Params.ContainsByPredicate([&Field](const FUEAssistToolParam& P) { return P.Name == Field.Key; }))
            {
                OutError = FString::Printf(TEXT("Action %d (%s) : argument inconnu « %s »."), Index + 1, *Tool->Name, *Field.Key);
                return false;
            }
        }

        for (const FUEAssistToolParam& P : Tool->Params)
        {
            if (P.Type == TEXT("string"))
            {
                FString Value;
                if (!Args.TryGetStringField(P.Name, Value))
                {
                    OutError = FString::Printf(TEXT("Action %d (%s) : argument texte « %s » manquant."), Index + 1, *Tool->Name, *P.Name);
                    return false;
                }
                if (P.Enum.Num() > 0 && !P.Enum.Contains(Value.ToLower()))
                {
                    OutError = FString::Printf(TEXT("Action %d (%s) : « %s » doit valoir %s."), Index + 1, *Tool->Name, *P.Name, *FString::Join(P.Enum, TEXT(", ")));
                    return false;
                }
            }
            else
            {
                double Value = 0.0;
                if (!Args.TryGetNumberField(P.Name, Value))
                {
                    OutError = FString::Printf(TEXT("Action %d (%s) : argument numérique « %s » manquant."), Index + 1, *Tool->Name, *P.Name);
                    return false;
                }
                if (P.Type == TEXT("integer") && !FMath::IsNearlyEqual(Value, FMath::RoundToDouble(Value)))
                {
                    OutError = FString::Printf(TEXT("Action %d (%s) : « %s » doit être un entier."), Index + 1, *Tool->Name, *P.Name);
                    return false;
                }
                if (P.Max > P.Min && (Value < P.Min || Value > P.Max))
                {
                    OutError = FString::Printf(TEXT("Action %d (%s) : « %s » = %g hors limites [%g, %g]."), Index + 1, *Tool->Name, *P.Name, Value, P.Min, P.Max);
                    return false;
                }
            }
        }
        TotalActors += Tool->ActorCost ? Tool->ActorCost(Args) : 0;
    }

    const int32 MaxActors = Rules->MaxActorsPerTask;
    if (TotalActors > MaxActors)
    {
        OutError = FString::Printf(TEXT("Le plan créerait %d acteurs ; la limite du projet est %d."), TotalActors, MaxActors);
        return false;
    }
    return true;
}

FString FUEAssistToolRegistry::DescribePlan(const FUEAssistActionPlan& Plan) const
{
    FString Text;
    if (!Plan.Summary.IsEmpty())
    {
        Text += Plan.Summary + TEXT("\n\n");
    }
    int32 TotalActors = 0;
    for (int32 Index = 0; Index < Plan.Actions.Num(); ++Index)
    {
        const FUEAssistAction& Action = Plan.Actions[Index];
        TArray<FString> Args;
        if (Action.Args.IsValid())
        {
            for (const TPair<FString, TSharedPtr<FJsonValue>>& Field : Action.Args->Values)
            {
                FString Value;
                if (Field.Value.IsValid() && Field.Value->TryGetString(Value))
                {
                    Args.Add(Field.Key + TEXT("=") + Value);
                }
            }
        }
        const FUEAssistToolDef* Tool = FindTool(Action.Tool);
        if (Tool && Tool->ActorCost && Action.Args.IsValid())
        {
            TotalActors += Tool->ActorCost(*Action.Args);
        }
        Text += FString::Printf(TEXT("%d. %s(%s)%s\n"), Index + 1, *Action.Tool, *FString::Join(Args, TEXT(", ")),
            Tool && Tool->Permission == EUEAssistPermission::Destroy ? TEXT("  [SUPPRESSION]") : TEXT(""));
    }
    Text += FString::Printf(TEXT("\nActeurs créés : %d. Tout est annulable en une fois (Ctrl+Z), sauf une sauvegarde."), TotalActors);
    return Text;
}

bool FUEAssistToolRegistry::IsInsideAllowedRoots(const FString& PackageName, const TArray<FString>& Roots)
{
    for (const FString& RawRoot : Roots)
    {
        FString Root = RawRoot.TrimStartAndEnd();
        while (Root.EndsWith(TEXT("/")))
        {
            Root.LeftChopInline(1);
        }
        if (Root.IsEmpty() || !FPackageName::IsValidLongPackageName(Root))
        {
            continue;
        }
        // Package names are case-insensitive in Unreal; the trailing slash keeps /Sandbox2 outside /Sandbox.
        if (PackageName.Equals(Root, ESearchCase::IgnoreCase) || PackageName.StartsWith(Root + TEXT("/"), ESearchCase::IgnoreCase))
        {
            return true;
        }
    }
    return false;
}

bool FUEAssistToolRegistry::CheckLevelWriteAccess(FString& OutReason) const
{
    if (!GEditor)
    {
        OutReason = TEXT("Éditeur indisponible.");
        return false;
    }
    if (GEditor->PlayWorld != nullptr)
    {
        OutReason = TEXT("Play In Editor en cours : arrête la session avant d'appliquer des actions.");
        return false;
    }
    UWorld* World = GEditor->GetEditorWorldContext().World();
    ULevel* Level = World ? World->GetCurrentLevel() : nullptr;
    if (!Level)
    {
        OutReason = TEXT("Aucun niveau ouvert.");
        return false;
    }

    const UUEAssistProjectSettings* Rules = GetDefault<UUEAssistProjectSettings>();
    const FString PrimaryRoot = Rules->GetPrimaryRoot();
    if (PrimaryRoot.IsEmpty() || !FPackageName::IsValidLongPackageName(PrimaryRoot))
    {
        OutReason = TEXT("Aucune racine autorisée valide dans les règles du projet (ex. /Game/UEAssist/AI_Sandbox).");
        return false;
    }
    const FString PackageName = Level->GetOutermost()->GetName();
    if (!IsInsideAllowedRoots(PackageName, Rules->AllowedContentRoots))
    {
        OutReason = FString::Printf(TEXT("Écriture bloquée : le niveau courant %s est hors des racines autorisées. Ouvre ou enregistre un niveau sous %s."), *PackageName, *PrimaryRoot);
        return false;
    }
    OutReason.Reset();
    return true;
}

bool FUEAssistToolRegistry::CreateSandboxLevel(FString& OutMessage)
{
    const FString Root = GetDefault<UUEAssistProjectSettings>()->GetPrimaryRoot();
    if (!GEditor || GEditor->PlayWorld != nullptr || Root.IsEmpty() || !FPackageName::IsValidLongPackageName(Root))
    {
        OutMessage = TEXT("Impossible de créer le niveau bac à sable (Play In Editor en cours ou racine autorisée invalide).");
        return false;
    }
    // Asks to save the current level when it has unsaved changes.
    UWorld* World = UEditorLoadingAndSavingUtils::NewBlankMap(true);
    if (!World)
    {
        OutMessage = TEXT("Création du niveau annulée.");
        return false;
    }
    const FString AssetPath = Root + TEXT("/Maps/AI_Sandbox_") + FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S"));
    if (!UEditorLoadingAndSavingUtils::SaveMap(World, AssetPath))
    {
        OutMessage = TEXT("Le niveau bac à sable n'a pas pu être enregistré sous ") + AssetPath;
        return false;
    }
    OutMessage = TEXT("Niveau bac à sable créé et ouvert : ") + AssetPath;
    return true;
}

FUEAssistToolResult FUEAssistToolRegistry::CompileBlueprints(int32 MaxBlueprints) const
{
    FUEAssistToolResult Result;
    IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
    FARFilter Filter;
    Filter.ClassPaths.Add(UBlueprint::StaticClass()->GetClassPathName());
    Filter.bRecursiveClasses = true;
    Filter.PackagePaths.Add(TEXT("/Game"));
    Filter.bRecursivePaths = true;
    TArray<FAssetData> Assets;
    Registry.GetAssets(Filter, Assets);

    int32 Compiled = 0;
    TArray<FString> Failed;
    for (const FAssetData& Asset : Assets)
    {
        if (Compiled >= MaxBlueprints)
        {
            break;
        }
        UBlueprint* Blueprint = Cast<UBlueprint>(Asset.GetAsset());
        if (!Blueprint)
        {
            continue;
        }
        FCompilerResultsLog Log;
        Log.bSilentMode = true;
        FKismetEditorUtilities::CompileBlueprint(Blueprint, EBlueprintCompileOptions::SkipGarbageCollection, &Log);
        ++Compiled;
        if (Blueprint->Status == BS_Error || Log.NumErrors > 0)
        {
            FString First;
            for (const TSharedRef<FTokenizedMessage>& Message : Log.Messages)
            {
                if (Message->GetSeverity() == EMessageSeverity::Error)
                {
                    First = Message->ToText().ToString();
                    break;
                }
            }
            Failed.Add(FString::Printf(TEXT("%s : %s"), *Asset.PackageName.ToString(), First.IsEmpty() ? TEXT("erreur de compilation") : *First));
        }
    }
    Result.bSuccess = Failed.IsEmpty();
    Result.Message = FString::Printf(TEXT("%d Blueprint(s) compilé(s)%s, %d en erreur."), Compiled, Assets.Num() > Compiled ? TEXT(" (limite atteinte)") : TEXT(""), Failed.Num());
    if (!Failed.IsEmpty())
    {
        Result.Message += TEXT("\n  ") + FString::Join(Failed, TEXT("\n  "));
    }
    return Result;
}

FUEAssistToolResult FUEAssistToolRegistry::ApplyPlan(const FUEAssistActionPlan& Plan, bool bForceConfirm)
{
    FUEAssistToolResult Result;
    if (Plan.Actions.IsEmpty())
    {
        Result.bSuccess = true;
        Result.Message = TEXT("Aucune action à appliquer.");
        return Result;
    }
    const bool bCreatesSandbox = Plan.Actions[0].Tool == TEXT("create_sandbox_level");
    if (!ValidatePlan(Plan, Result.Message) || (!bCreatesSandbox && !CheckLevelWriteAccess(Result.Message)))
    {
        return Result;
    }

    auto HasPermission = [this, &Plan](EUEAssistPermission Permission)
    {
        return Plan.Actions.ContainsByPredicate([this, Permission](const FUEAssistAction& Action)
        {
            const FUEAssistToolDef* Tool = FindTool(Action.Tool);
            return Tool && Tool->Permission == Permission;
        });
    };
    const UUEAssistProjectSettings* Rules = GetDefault<UUEAssistProjectSettings>();
    const bool bDestroys = HasPermission(EUEAssistPermission::Destroy);
    const bool bCompiles = HasPermission(EUEAssistPermission::Compile);
    if (bForceConfirm || bDestroys || Rules->bConfirmBeforeWrite || (bCompiles && Rules->bConfirmCompile))
    {
        const FText Title = bDestroys ? LOCTEXT("ConfirmDestroyTitle", "Confirmer une suppression UE Assist") : LOCTEXT("ConfirmApplyTitle", "Appliquer le plan UE Assist");
        if (!UEAssist::Confirm(Title, FText::FromString(DescribePlan(Plan))))
        {
            Result.bCancelled = true;
            Result.Message = TEXT("Application annulée par l'utilisateur.");
            return Result;
        }
    }

    TArray<FString> Lines;
    if (bCreatesSandbox)
    {
        FString Message;
        const bool bCreated = CreateSandboxLevel(Message);
        Lines.Add(Message);
        if (!bCreated || !CheckLevelWriteAccess(Result.Message))
        {
            Result.Message = FString::Join(Lines, TEXT("\n")) + (Result.Message.IsEmpty() ? FString() : TEXT("\n") + Result.Message);
            return Result;
        }
    }

    FUEAssistActionContext Context;
    Context.World = GEditor->GetEditorWorldContext().World();
    Context.Level = Context.World->GetCurrentLevel();

    {
        static const FJsonObject EmptyArgs;
        const FScopedTransaction Transaction(LOCTEXT("ApplyPlanTransaction", "UE Assist : appliquer le plan"));
        for (const FUEAssistAction& Action : Plan.Actions)
        {
            const FUEAssistToolDef* Tool = FindTool(Action.Tool);
            Lines.Add(FString::Printf(TEXT("%s : %s"), *Action.Tool, *Tool->Execute(Action.Args.IsValid() ? *Action.Args : EmptyArgs, Context)));
        }
    }

    if (Context.bSaveRequested && Context.bFailed)
    {
        // A partly applied plan stays undoable (Ctrl+Z) instead of being written to disk.
        Lines.Add(TEXT("Niveau non sauvegardé : une action a échoué (annule avec Ctrl+Z ou corrige puis enregistre)."));
    }
    else if (Context.bSaveRequested)
    {
        const bool bSaved = FEditorFileUtils::SaveCurrentLevel();
        Lines.Add(bSaved ? TEXT("Niveau sauvegardé.") : TEXT("Le niveau n'a pas été sauvegardé."));
        Context.bFailed |= !bSaved;
    }
    if (Context.bCompileBlueprintsRequested)
    {
        const FUEAssistToolResult Compile = CompileBlueprints();
        Lines.Add(Compile.Message);
        Context.bFailed |= !Compile.bSuccess;
    }
    GEditor->RedrawLevelEditingViewports(true);

    Result.bSuccess = !Context.bFailed;
    Result.Message = FString::Join(Lines, TEXT("\n")) + TEXT("\nAnnulable en une fois avec Ctrl+Z (sauf la sauvegarde).");
    FUEAssistRunLogger::Append(FString::Printf(TEXT("ApplyPlan success=%s actors=%d actions=%d"), Result.bSuccess ? TEXT("true") : TEXT("false"), Context.CreatedActors, Plan.Actions.Num()));
    return Result;
}

FUEAssistToolResult FUEAssistToolRegistry::GetCurrentMapInfo() const
{
    FUEAssistToolResult Result;
    if (!GEditor || !GEditor->GetEditorWorldContext().World())
    {
        Result.Message = TEXT("Aucun monde éditeur actif.");
        return Result;
    }
    UWorld* World = GEditor->GetEditorWorldContext().World();
    Result.bSuccess = true;
    Result.Message = FString::Printf(TEXT("World=%s Package=%s Actors=%d"), *World->GetName(), *World->GetPackage()->GetName(), World->GetCurrentLevel() ? World->GetCurrentLevel()->Actors.Num() : 0);
    return Result;
}

FUEAssistToolResult FUEAssistToolRegistry::GetSelectedActorsInfo() const
{
    FUEAssistToolResult Result;
    if (!GEditor)
    {
        Result.Message = TEXT("Éditeur indisponible.");
        return Result;
    }
    TArray<FString> Names;
    for (FSelectionIterator It(*GEditor->GetSelectedActors()); It; ++It)
    {
        if (const AActor* Actor = Cast<AActor>(*It))
        {
            Names.Add(Actor->GetActorLabel());
        }
    }
    Result.bSuccess = true;
    Result.Message = FString::Printf(TEXT("SelectedActors=%d [%s]"), Names.Num(), *FString::Join(Names, TEXT(", ")));
    return Result;
}

#undef LOCTEXT_NAMESPACE
