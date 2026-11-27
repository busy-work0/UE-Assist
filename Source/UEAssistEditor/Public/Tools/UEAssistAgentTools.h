#pragma once

#include "CoreMinimal.h"
#include "AI/UEAssistAgent.h"
#include "Extension/UEAssistExtension.h"
#include "Tools/UEAssistToolRegistry.h"
#include "Tools/UEAssistVerify.h"

/**
 * Tools of the agent mode. Read tools (level, actors, properties, assets, project files) run at once. Write tools
 * (properties, transforms, deletion, typed level tools, Python, console) follow the project rules: permission, allowed
 * roots, confirmation (always for deletions, Python with risky patterns and console commands), one undoable transaction.
 * After a successful write the state is read back and a one-line verdict ends the observation (see UEAssist::Verify).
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
    // The project rules or the editor setup refuse this tool whatever its arguments (deletions or Python forbidden, Python
    // plugin missing): such a refusal says nothing about the model (reliability statistics).
    bool IsForbiddenByRules(const FString& Tool) const;
    // Same; after a successful write the state is read back (UEAssist::Verify, no model call): OutCheck holds the
    // verdict, whose line ends the observation. None for reads, failures and refusals.
    FString Execute(const FString& Tool, const TSharedPtr<FJsonObject>& Args, bool& bOutError, FUEAssistVerification& OutCheck);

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
    // The tool call itself; write tools fill OutCheck with their post-condition (left None when they have none).
    FString Dispatch(const FString& Tool, const TSharedPtr<FJsonObject>& Args, bool& bOutError, FUEAssistVerification& OutCheck);
    FString SetProperty(const FString& ActorName, const FString& Property, const FString& Value, bool& bOutError, FUEAssistVerification& OutCheck);
    FString TransformActor(const FJsonObject& Args, bool& bOutError, FUEAssistVerification& OutCheck);
    FString DeleteActor(const FString& ActorName, bool& bOutError, FUEAssistVerification& OutCheck);
    FString RunPython(const FString& Summary, const FString& Script, bool& bOutError);
    FString RunConsole(const FString& Command, bool& bOutError, FUEAssistVerification& OutCheck);
    FString RunRegistryTool(const FString& Tool, const TSharedPtr<FJsonObject>& Args, bool& bOutError, FUEAssistVerification& OutCheck);
    // Current level as the level tools change it (AI actors, dirty flag, writable), read before and after one runs.
    FUEAssistLevelProbe ReadLevelProbe() const;

    // Level writes: editor world open, not playing, level inside the allowed roots.
    bool CanWriteLevel(FString& OutReason) const;
    bool ConfirmWrite(const FString& Title, const FString& Detail, bool bAlways) const;

    // Tools added by extensions (IUEAssistExtension), with the extension that provides each one.
    void AddExtensionTools();
    FString RunExtensionTool(const FString& Tool, const TSharedPtr<FJsonObject>& Args, bool& bOutError, FUEAssistVerification& OutCheck);

    TSharedPtr<FUEAssistToolRegistry> Registry;
    TArray<FUEAssistAgentToolSpec> Specs;
    TMap<FString, FUEAssistExtensionTool> ExtensionTools;
    TMap<FString, FString> ExtensionOfTool;
};
