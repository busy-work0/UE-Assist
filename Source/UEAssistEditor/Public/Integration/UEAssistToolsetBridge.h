#pragma once

#include "CoreMinimal.h"

class FUEAssistToolRegistry;

/**
 * Exposes the plugin tools as toolset "UEAssist" in Unreal's Toolset Registry, which feeds the Unreal MCP server
 * and Epic's AI Assistant. External agents then call the same validated tools (limits, allowed roots, one undoable
 * transaction) and every write is confirmed by the user. No-op when the engine has no Toolset Registry.
 */
namespace UEAssist::ToolsetBridge
{
    UEASSISTEDITOR_API void Register(TSharedPtr<FUEAssistToolRegistry> Tools);
    UEASSISTEDITOR_API void Unregister();
    UEASSISTEDITOR_API bool IsRegistered();
    UEASSISTEDITOR_API bool IsSupported();

    // Toolset schema in the Toolset Registry format: {name, version, description, tools: [{name, description, inputSchema}]}.
    UEASSISTEDITOR_API FString BuildSchemaJson(const FUEAssistToolRegistry& Tools);
}
