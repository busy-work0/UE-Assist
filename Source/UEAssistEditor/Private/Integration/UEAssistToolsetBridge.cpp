#include "Integration/UEAssistToolsetBridge.h"

#include "Core/UEAssistJson.h"
#include "Runtime/UEAssistRunLogger.h"
#include "Tools/UEAssistToolRegistry.h"

#if WITH_UE_ASSIST_TOOLSET
#include "Async/Async.h"
#include "Editor.h"
#include "ToolsetRegistry/Toolset.h"
#include "ToolsetRegistry/ToolsetRegistrySubsystem.h"
#endif

namespace
{
    const TCHAR* ToolsetName = TEXT("UEAssist");
    const TCHAR* ToolsetVersion = TEXT("0.5");
    const TCHAR* ToolsetDescription = TEXT(
        "UE Assist level tools for Unreal Editor: grids, natural scattering (deterministic seed), floor, lighting presets, "
        "sandbox level, Blueprint compilation, cleanup of AI-created actors. Distances in centimeters. "
        "Writes stay inside the project's allowed roots, run as one undoable transaction and are confirmed by the user.");
}

FString UEAssist::ToolsetBridge::BuildSchemaJson(const FUEAssistToolRegistry& Tools)
{
    TArray<TSharedPtr<FJsonValue>> Items;
    for (const FUEAssistToolDef& Tool : Tools.GetTools())
    {
        TSharedRef<FJsonObject> Item = MakeShared<FJsonObject>();
        Item->SetStringField(TEXT("name"), FString(ToolsetName) + TEXT(".") + Tool.Name);
        Item->SetStringField(TEXT("description"), FString::Printf(TEXT("%s [permission: %s]"), *Tool.Description, *FUEAssistToolRegistry::PermissionName(Tool.Permission)));
        Item->SetObjectField(TEXT("inputSchema"), FUEAssistToolRegistry::BuildArgsSchema(Tool, true));
        Items.Add(MakeShared<FJsonValueObject>(Item));
    }
    TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
    Root->SetStringField(TEXT("name"), ToolsetName);
    Root->SetStringField(TEXT("version"), ToolsetVersion);
    Root->SetStringField(TEXT("description"), ToolsetDescription);
    Root->SetArrayField(TEXT("tools"), Items);
    return UEAssist::Json::Serialize(Root);
}

#if WITH_UE_ASSIST_TOOLSET

namespace
{
    using FToolCallResult = TValueOrError<FString, FString>;

    class FUEAssistToolset : public UE::ToolsetRegistry::FToolset
    {
    public:
        explicit FUEAssistToolset(TWeakPtr<FUEAssistToolRegistry> InTools)
            : Tools(MoveTemp(InTools))
        {
        }

        virtual FString GetToolsetName() const override { return ToolsetName; }
        virtual FString GetToolsetVersion() const override { return ToolsetVersion; }
        virtual FString GetToolsetDescription() const override { return ToolsetDescription; }

    protected:
        virtual TFuture<FToolCallResult> ExecuteToolInternal(const FString& ToolName, const FString& JsonInput) override
        {
            TSharedRef<TPromise<FToolCallResult>> Promise = MakeShared<TPromise<FToolCallResult>>();
            TFuture<FToolCallResult> Future = Promise->GetFuture();
            TWeakPtr<FUEAssistToolRegistry> WeakTools = Tools;
            // MCP requests arrive on a server thread; editor changes and dialogs belong to the game thread.
            auto Run = [Promise, WeakTools, ToolName, JsonInput]()
            {
                const TSharedPtr<FUEAssistToolRegistry> Registry = WeakTools.Pin();
                if (!Registry.IsValid())
                {
                    Promise->EmplaceValue(MakeError(FString(TEXT("UE Assist n'est plus chargé."))));
                    return;
                }
                const FString Trimmed = JsonInput.TrimStartAndEnd();
                const TSharedPtr<FJsonObject> Args = Trimmed.IsEmpty() ? MakeShared<FJsonObject>() : UEAssist::Json::Parse(Trimmed);
                if (!Args.IsValid())
                {
                    Promise->EmplaceValue(MakeError(FString(TEXT("Arguments JSON invalides."))));
                    return;
                }
                const FUEAssistToolResult Result = Registry->ExecuteExternal(ToolName, Args);
                if (!Result.bSuccess)
                {
                    Promise->EmplaceValue(MakeError(Result.Message.IsEmpty() ? FString(TEXT("Échec.")) : Result.Message));
                    return;
                }
                TSharedRef<FJsonObject> Output = MakeShared<FJsonObject>();
                Output->SetBoolField(TEXT("success"), true);
                Output->SetStringField(TEXT("message"), Result.Message);
                Promise->EmplaceValue(MakeValue(UEAssist::Json::Serialize(Output)));
            };
            if (IsInGameThread())
            {
                Run();
            }
            else
            {
                AsyncTask(ENamedThreads::GameThread, MoveTemp(Run));
            }
            return Future;
        }

        virtual FString GetJsonSchemaInternal() const override
        {
            const TSharedPtr<FUEAssistToolRegistry> Registry = Tools.Pin();
            return Registry.IsValid() ? UEAssist::ToolsetBridge::BuildSchemaJson(*Registry) : FString();
        }

    private:
        TWeakPtr<FUEAssistToolRegistry> Tools;
    };

    TSharedPtr<FUEAssistToolset> RegisteredToolset;

    UToolsetRegistrySubsystem* FindSubsystem()
    {
        if (!GEditor)
        {
            return nullptr;
        }
        const TValueOrError<TObjectPtr<UToolsetRegistrySubsystem>, FString> Subsystem = UToolsetRegistrySubsystem::Get();
        return Subsystem.HasValue() ? Subsystem.GetValue().Get() : nullptr;
    }
}

bool UEAssist::ToolsetBridge::IsSupported()
{
    return true;
}

void UEAssist::ToolsetBridge::Register(TSharedPtr<FUEAssistToolRegistry> Tools)
{
    if (RegisteredToolset.IsValid() || !Tools.IsValid())
    {
        return;
    }
    UToolsetRegistrySubsystem* Subsystem = FindSubsystem();
    if (!Subsystem)
    {
        FUEAssistRunLogger::Append(TEXT("Toolset Registry indisponible : outils non exposés à MCP / AI Assistant."));
        return;
    }
    TSharedPtr<FUEAssistToolset> Toolset = MakeShared<FUEAssistToolset>(Tools);
    if (Subsystem->ToolsetRegistry.RegisterToolset(Toolset))
    {
        RegisteredToolset = Toolset;
        FUEAssistRunLogger::Append(TEXT("Outils UE Assist exposés dans le Toolset Registry (toolset UEAssist)."));
    }
}

void UEAssist::ToolsetBridge::Unregister()
{
    if (!RegisteredToolset.IsValid())
    {
        return;
    }
    if (UToolsetRegistrySubsystem* Subsystem = FindSubsystem())
    {
        Subsystem->ToolsetRegistry.UnregisterToolset(RegisteredToolset);
    }
    RegisteredToolset.Reset();
}

bool UEAssist::ToolsetBridge::IsRegistered()
{
    return RegisteredToolset.IsValid();
}

#else

bool UEAssist::ToolsetBridge::IsSupported() { return false; }
void UEAssist::ToolsetBridge::Register(TSharedPtr<FUEAssistToolRegistry>) {}
void UEAssist::ToolsetBridge::Unregister() {}
bool UEAssist::ToolsetBridge::IsRegistered() { return false; }

#endif
