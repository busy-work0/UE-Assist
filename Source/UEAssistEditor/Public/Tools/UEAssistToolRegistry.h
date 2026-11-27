#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

enum class EUEAssistPermission : uint8
{
    Read,
    Create,
    Modify,
    Compile,
    Destroy,
    ProjectCritical
};

struct FUEAssistToolResult
{
    bool bSuccess = false;
    bool bCancelled = false;
    FString Message;
};

struct FUEAssistToolParam
{
    FString Name;
    FString Type;
    FString Description;
    double Min = 0.0;
    double Max = 0.0;
    TArray<FString> Enum;
};

struct FUEAssistActionContext;
class AActor;

/** A tool is declared once; its JSON schema, prompt catalog and manifest are generated from this definition. */
struct FUEAssistToolDef
{
    FString Name;
    FString Description;
    EUEAssistPermission Permission = EUEAssistPermission::Read;
    TArray<FUEAssistToolParam> Params;
    FString Example;
    bool bPlannable = true;
    TFunction<int32(const FJsonObject&)> ActorCost;
    TFunction<FString(const FJsonObject&, FUEAssistActionContext&)> Execute;
};

struct FUEAssistAction
{
    FString Tool;
    TSharedPtr<FJsonObject> Args;
};

struct FUEAssistActionPlan
{
    FString Summary;
    TArray<FUEAssistAction> Actions;
};

class UEASSISTEDITOR_API FUEAssistToolRegistry
{
public:
    static constexpr int32 MaxActionsPerPlan = 20;

    FUEAssistToolRegistry();

    const TArray<FUEAssistToolDef>& GetTools() const { return Tools; }
    const FUEAssistToolDef* FindTool(const FString& Name) const;

    FString GetToolManifestJson() const;
    // Strict JSON schema (anyOf per tool, closed objects) used to constrain local grammar and online structured outputs.
    TSharedRef<FJsonObject> BuildPlanSchema() const;
    FString BuildPlanInstructions() const;
    FString DescribeLevelContext() const;

    static bool ParsePlan(const FString& Text, FUEAssistActionPlan& OutPlan, FString& OutError);
    bool ValidatePlan(const FUEAssistActionPlan& Plan, FString& OutError) const;
    FString DescribePlan(const FUEAssistActionPlan& Plan) const;

    // Validates, asks for confirmation when the project rules require it (always for deletions and when bForceConfirm),
    // then runs the whole plan as one undoable transaction. Saving and Blueprint compilation happen after the transaction.
    FUEAssistToolResult ApplyPlan(const FUEAssistActionPlan& Plan, bool bForceConfirm = false);
    // One tool called by an external agent (Toolset Registry: Unreal MCP, Epic AI Assistant). Writes are always confirmed.
    FUEAssistToolResult ExecuteExternal(const FString& ToolName, const TSharedPtr<FJsonObject>& Args);
    static TSharedRef<FJsonObject> BuildArgsSchema(const FUEAssistToolDef& Tool, bool bWithRanges);

    bool CreateSandboxLevel(FString& OutMessage);
    FUEAssistToolResult CompileBlueprints(int32 MaxBlueprints = 300) const;

    FUEAssistToolResult GetCurrentMapInfo() const;
    FUEAssistToolResult GetSelectedActorsInfo() const;

    bool CheckLevelWriteAccess(FString& OutReason) const;
    static bool IsInsideAllowedRoots(const FString& PackageName, const TArray<FString>& Roots);
    // Actor created by UE Assist: tag UE_ASSIST, or the UE_ASSIST folder (or a subfolder). Exactly what clear_ai_actors
    // deletes and what the agent's read-back counts.
    static bool IsAIActor(const AActor* Actor);
    static FString PermissionName(EUEAssistPermission Permission);

private:
    void RegisterBuiltInTools();

    TArray<FUEAssistToolDef> Tools;
};
