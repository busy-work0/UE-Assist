#include "AI/UEAssistPython.h"

#include "IPythonScriptPlugin.h"
#include "ScopedTransaction.h"

namespace UEAssist::Python
{
    bool IsAvailable()
    {
        const IPythonScriptPlugin* Plugin = IPythonScriptPlugin::Get();
        return Plugin && Plugin->IsPythonAvailable();
    }

    FUEAssistPythonResult Run(const FString& Script, const FString& TransactionLabel)
    {
        FUEAssistPythonResult Result;
        IPythonScriptPlugin* Plugin = IPythonScriptPlugin::Get();
        if (!Plugin || !Plugin->IsPythonAvailable())
        {
            Result.bAvailable = false;
            Result.Error = TEXT("Le plugin « Python Editor Script Plugin » n'est pas activé (Edit > Plugins).");
            return Result;
        }

        FPythonCommandEx Command;
        Command.ExecutionMode = EPythonCommandExecutionMode::ExecuteFile;
        Command.FileExecutionScope = EPythonFileExecutionScope::Private;
        Command.Flags = EPythonCommandFlags::Unattended;
        Command.Command = Script;
        {
            const FScopedTransaction Transaction(FText::FromString(TransactionLabel));
            Result.bSuccess = Plugin->ExecPythonCommandEx(Command);
        }

        TArray<FString> Lines;
        for (const FPythonLogOutputEntry& Entry : Command.LogOutput)
        {
            Lines.Add(Entry.Type == EPythonLogOutputType::Error ? TEXT("[erreur] ") + Entry.Output : Entry.Output);
        }
        Result.Output = FString::Join(Lines, TEXT("\n")).TrimStartAndEnd();
        if (!Result.bSuccess)
        {
            Result.Error = Command.CommandResult.IsEmpty() ? Result.Output : Command.CommandResult;
        }
        return Result;
    }

    TArray<FString> FindRiskyPatterns(const FString& Script)
    {
        static const TCHAR* Patterns[] = {
            TEXT("subprocess"), TEXT("os.system"), TEXT("os.remove"), TEXT("os.unlink"), TEXT("os.rename"), TEXT("shutil.rmtree"), TEXT("shutil.move"), TEXT("rmdir"), TEXT("unlink("),
            TEXT("socket"), TEXT("urllib"), TEXT("requests"), TEXT("http.client"), TEXT("delete_asset"), TEXT("delete_loaded_asset"), TEXT("delete_directory"),
            TEXT("rename_asset"), TEXT("rename_directory"), TEXT("save_asset"), TEXT("save_directory"), TEXT("save_packages"), TEXT("save_loaded_asset"),
            TEXT("destroy_actor"), TEXT("__import__"), TEXT("importlib"), TEXT("ctypes"), TEXT("eval("), TEXT("exec("), TEXT("open(")
        };
        TArray<FString> Found;
        for (const TCHAR* Pattern : Patterns)
        {
            if (Script.Contains(Pattern))
            {
                Found.Add(Pattern);
            }
        }
        return Found;
    }
}
