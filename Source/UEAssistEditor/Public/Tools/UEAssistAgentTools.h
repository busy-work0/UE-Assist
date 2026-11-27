#pragma once

#include "CoreMinimal.h"
#include "AI/UEAssistAgent.h"
#include "Extension/UEAssistExtension.h"
#include "Tools/UEAssistToolRegistry.h"

/**
 * Tools of the agent mode. Read tools (level, actors, properties, assets, project files) run at once. Write tools
 * (properties, transforms, deletion, typed level tools, Python, console) follow the project rules: permission, allowed
 * roots, confirmation (always for deletions, Python with risky patterns and console commands), one undoable transaction.
 * Game thread only.
 */
class UEASSISTEDITOR_API FUEAssistAgentTools
{
public:
    explicit FUEAssistAgentTools(TSharedPtr<FUEAssistToolRegistry> InRegistry);

    const TArray<FUEAssistAgentToolSpec>& GetSpecs() const { return Specs; }
    const FUEAssistAgentToolSpec* Find(const FString& Name) const;
    // Observation text for the model; bOutError when the call failed or was refused.
    FString Execute(const FString& Tool, const TSharedPtr<FJsonObject>& Args, bool& bOutError);

    // Project-relative path of a readable project file (no build output, no parent folders); empty when refused.
    static FString ResolveReadablePath(const FString& RelativePath, FString& OutError);
    static bool IsBlockedConsoleCommand(const FString& Command);

private:
    void AddSpec(const TCHAR* Name, const TCHAR* Description, bool bWrites, std::initializer_list<FUEAssistToolParam> Params);

    FString GetLevelInfo() const;
    FString ListActors(const FString& Filter) const;
    FString GetActor(const FString& Name, const FString& Filter, bool& bOutError) const;
    FString ListAssets(const FString& Path, const FString& ClassFilter, bool& bOutError) const;
    FString ReadFile(const FString& Path, bool& bOutError) const;
    FString ListFiles(const FString& Dir, bool& bOutError) const;
    FString SetProperty(const FString& ActorName, const FString& Property, const FString& Value, bool& bOutError);
    FString TransformActor(const FJsonObject& Args, bool& bOutError);
    FString DeleteActor(const FString& ActorName, bool& bOutError);
    FString RunPython(const FString& Summary, const FString& Script, bool& bOutError);
    FString RunConsole(const FString& Command, bool& bOutError);
    FString RunRegistryTool(const FString& Tool, const TSharedPtr<FJsonObject>& Args, bool& bOutError);

    // Level writes: editor world open, not playing, level inside the allowed roots.
    bool CanWriteLevel(FString& OutReason) const;
    bool ConfirmWrite(const FString& Title, const FString& Detail, bool bAlways) const;

    // Tools added by extensions (IUEAssistExtension), with the extension that provides each one.
    void AddExtensionTools();
    FString RunExtensionTool(const FString& Tool, const TSharedPtr<FJsonObject>& Args, bool& bOutError);

    TSharedPtr<FUEAssistToolRegistry> Registry;
    TArray<FUEAssistAgentToolSpec> Specs;
    TMap<FString, FUEAssistExtensionTool> ExtensionTools;
    TMap<FString, FString> ExtensionOfTool;
};
