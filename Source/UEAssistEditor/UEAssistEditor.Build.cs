using System.IO;
using UnrealBuildTool;

public class UEAssistEditor : ModuleRules
{
    public UEAssistEditor(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

        PublicDependencyModuleNames.AddRange(new string[]
        {
            "Core",
            "CoreUObject",
            "Engine",
            "DeveloperSettings",
            "Json"
        });

        PrivateDependencyModuleNames.AddRange(new string[]
        {
            "Slate",
            "SlateCore",
            "InputCore",
            "UnrealEd",
            "EditorSubsystem",
            "ToolMenus",
            "Settings",
            "DesktopPlatform",
            "HTTP",
            "Sockets",
            "Projects",
            "AssetTools",
            "AssetRegistry",
            "MediaAssets",
            "StaticMeshEditor"
        });

        // Interfaces only (virtual calls through the loaded module): no link dependency on these modules.
        PrivateIncludePathModuleNames.Add("PythonScriptPlugin");
        if (Target.bWithLiveCoding)
        {
            PrivateIncludePathModuleNames.Add("LiveCoding");
        }

        // Toolset Registry (experimental, UE 5.8+) exposes the plugin tools to Unreal MCP and Epic's AI Assistant.
        // Engines without it still build: the bridge compiles to no-ops.
        bool bHasToolsetRegistry = Directory.Exists(Path.Combine(EngineDirectory, "Plugins", "Experimental", "ToolsetRegistry"));
        if (bHasToolsetRegistry)
        {
            PrivateDependencyModuleNames.Add("ToolsetRegistry");
        }
        PrivateDefinitions.Add("WITH_UE_ASSIST_TOOLSET=" + (bHasToolsetRegistry ? "1" : "0"));

        if (Target.Platform == UnrealTargetPlatform.Win64)
        {
            PublicSystemLibraries.Add("Advapi32.lib");
        }
    }
}
