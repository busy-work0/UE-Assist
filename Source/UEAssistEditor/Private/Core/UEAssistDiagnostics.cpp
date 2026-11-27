#include "Core/UEAssistDiagnostics.h"

#include "Internationalization/Regex.h"

namespace UEAssist::Diagnostics
{
    TArray<FUEAssistDiagnostic> Parse(const FString& LogText)
    {
        static const FRegexPattern Compiler(TEXT("^\\s*(?:\\[[^\\]]*\\]\\s*)?(.+?)\\((\\d+)(?:,\\d+)?\\)\\s*:\\s*(fatal error|error|warning)\\s+([A-Za-z]+\\d+)\\s*:\\s*(.*)$"));
        static const FRegexPattern Clang(TEXT("^\\s*(.+?):(\\d+):\\d+:\\s*(fatal error|error|warning):\\s*(.*)$"));
        static const FRegexPattern Linker(TEXT("^\\s*(.+?)\\s*:\\s*(fatal error|error)\\s+(LNK\\d+)\\s*:\\s*(.*)$"));
        static const FRegexPattern HeaderTool(TEXT("^\\s*(.+?)\\((\\d+)\\)\\s*:\\s*Error:\\s*(.*)$"));

        TArray<FUEAssistDiagnostic> Result;
        TSet<FString> Seen;
        TArray<FString> Lines;
        LogText.ParseIntoArrayLines(Lines);
        for (const FString& Line : Lines)
        {
            FUEAssistDiagnostic Diagnostic;
            bool bMatched = false;
            {
                FRegexMatcher Matcher(Compiler, Line);
                if (Matcher.FindNext())
                {
                    Diagnostic.File = Matcher.GetCaptureGroup(1).TrimStartAndEnd();
                    Diagnostic.Line = FCString::Atoi(*Matcher.GetCaptureGroup(2));
                    Diagnostic.Severity = Matcher.GetCaptureGroup(3).Contains(TEXT("error")) ? TEXT("error") : TEXT("warning");
                    Diagnostic.Code = Matcher.GetCaptureGroup(4);
                    Diagnostic.Message = Matcher.GetCaptureGroup(5).TrimStartAndEnd();
                    bMatched = true;
                }
            }
            if (!bMatched)
            {
                FRegexMatcher Matcher(Linker, Line);
                if (Matcher.FindNext())
                {
                    Diagnostic.File = Matcher.GetCaptureGroup(1).TrimStartAndEnd();
                    Diagnostic.Severity = TEXT("error");
                    Diagnostic.Code = Matcher.GetCaptureGroup(3);
                    Diagnostic.Message = Matcher.GetCaptureGroup(4).TrimStartAndEnd();
                    bMatched = true;
                }
            }
            if (!bMatched)
            {
                FRegexMatcher Matcher(HeaderTool, Line);
                if (Matcher.FindNext())
                {
                    Diagnostic.File = Matcher.GetCaptureGroup(1).TrimStartAndEnd();
                    Diagnostic.Line = FCString::Atoi(*Matcher.GetCaptureGroup(2));
                    Diagnostic.Severity = TEXT("error");
                    Diagnostic.Code = TEXT("UHT");
                    Diagnostic.Message = Matcher.GetCaptureGroup(3).TrimStartAndEnd();
                    bMatched = true;
                }
            }
            if (!bMatched)
            {
                FRegexMatcher Matcher(Clang, Line);
                if (Matcher.FindNext())
                {
                    Diagnostic.File = Matcher.GetCaptureGroup(1).TrimStartAndEnd();
                    Diagnostic.Line = FCString::Atoi(*Matcher.GetCaptureGroup(2));
                    Diagnostic.Severity = Matcher.GetCaptureGroup(3).Contains(TEXT("error")) ? TEXT("error") : TEXT("warning");
                    Diagnostic.Message = Matcher.GetCaptureGroup(4).TrimStartAndEnd();
                    bMatched = true;
                }
            }
            if (!bMatched)
            {
                continue;
            }
            const FString Key = FString::Printf(TEXT("%s|%d|%s|%s"), *Diagnostic.File, Diagnostic.Line, *Diagnostic.Code, *Diagnostic.Message);
            if (!Seen.Contains(Key))
            {
                Seen.Add(Key);
                Result.Add(Diagnostic);
            }
        }
        return Result;
    }

    int32 CountErrors(const TArray<FUEAssistDiagnostic>& Diagnostics)
    {
        int32 Count = 0;
        for (const FUEAssistDiagnostic& Diagnostic : Diagnostics)
        {
            Count += Diagnostic.Severity == TEXT("error") ? 1 : 0;
        }
        return Count;
    }

    FString Format(const TArray<FUEAssistDiagnostic>& Diagnostics, int32 MaxItems)
    {
        TArray<const FUEAssistDiagnostic*> Ordered;
        for (const FUEAssistDiagnostic& Diagnostic : Diagnostics)
        {
            if (Diagnostic.Severity == TEXT("error")) { Ordered.Add(&Diagnostic); }
        }
        for (const FUEAssistDiagnostic& Diagnostic : Diagnostics)
        {
            if (Diagnostic.Severity != TEXT("error")) { Ordered.Add(&Diagnostic); }
        }

        FString Text;
        for (int32 Index = 0; Index < Ordered.Num() && Index < MaxItems; ++Index)
        {
            const FUEAssistDiagnostic& D = *Ordered[Index];
            Text += D.Line > 0
                ? FString::Printf(TEXT("%s(%d): %s %s: %s\n"), *D.File, D.Line, *D.Severity, *D.Code, *D.Message)
                : FString::Printf(TEXT("%s: %s %s: %s\n"), *D.File, *D.Severity, *D.Code, *D.Message);
        }
        if (Ordered.Num() > MaxItems)
        {
            Text += FString::Printf(TEXT("... %d autres messages.\n"), Ordered.Num() - MaxItems);
        }
        return Text;
    }
}
