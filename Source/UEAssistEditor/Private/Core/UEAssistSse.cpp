#include "Core/UEAssistSse.h"

void FUEAssistSseParser::Feed(const uint8* Bytes, int32 Num, FOnEvent OnEvent)
{
    if (Num <= 0)
    {
        return;
    }
    Pending.Append(Bytes, Num);

    int32 LineStart = 0;
    for (int32 Index = 0; Index < Pending.Num(); ++Index)
    {
        if (Pending[Index] != '\n')
        {
            continue;
        }
        int32 Len = Index - LineStart;
        if (Len > 0 && Pending[LineStart + Len - 1] == '\r')
        {
            --Len;
        }
        ProcessLine(Pending.GetData() + LineStart, Len, OnEvent);
        LineStart = Index + 1;
    }

    if (LineStart > 0)
    {
        Pending.RemoveAt(0, LineStart, EAllowShrinking::No);
    }
}

void FUEAssistSseParser::Flush(FOnEvent OnEvent)
{
    if (Pending.Num() > 0)
    {
        int32 Len = Pending.Num();
        if (Pending[Len - 1] == '\r')
        {
            --Len;
        }
        ProcessLine(Pending.GetData(), Len, OnEvent);
        Pending.Reset();
    }
    Dispatch(OnEvent);
}

void FUEAssistSseParser::ProcessLine(const uint8* Line, int32 Len, FOnEvent OnEvent)
{
    if (Len == 0)
    {
        Dispatch(OnEvent);
        return;
    }
    if (Line[0] == ':')
    {
        return;
    }

    const FUTF8ToTCHAR Converted(reinterpret_cast<const ANSICHAR*>(Line), Len);
    const FString Text(Converted.Length(), Converted.Get());

    FString Field = Text;
    FString Value;
    int32 Colon = INDEX_NONE;
    if (Text.FindChar(TEXT(':'), Colon))
    {
        Field = Text.Left(Colon);
        Value = Text.Mid(Colon + 1);
        if (Value.StartsWith(TEXT(" ")))
        {
            Value.RightChopInline(1);
        }
    }

    if (Field == TEXT("data"))
    {
        if (bHasData)
        {
            Data += TEXT("\n");
        }
        Data += Value;
        bHasData = true;
    }
    else if (Field == TEXT("event"))
    {
        EventName = Value;
    }
}

void FUEAssistSseParser::Dispatch(FOnEvent OnEvent)
{
    if (bHasData)
    {
        OnEvent(EventName, Data);
    }
    EventName.Reset();
    Data.Reset();
    bHasData = false;
}
