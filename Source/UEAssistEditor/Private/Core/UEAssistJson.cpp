#include "Core/UEAssistJson.h"

#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace UEAssist::Json
{
    bool SaveFile(const FString& Path, const TSharedRef<FJsonObject>& Object)
    {
        const FString Text = Serialize(Object);
        const FString Temp = Path + TEXT(".tmp");
        if (FFileHelper::SaveStringToFile(Text, *Temp, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)
            && IFileManager::Get().Move(*Path, *Temp, true, true, true, true))
        {
            return true;
        }
        IFileManager::Get().Delete(*Temp, false, true, true);
        return FFileHelper::SaveStringToFile(Text, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
    }

    TSharedPtr<FJsonObject> Parse(const FString& Text)
    {
        TSharedPtr<FJsonObject> Object;
        const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
        if (!FJsonSerializer::Deserialize(Reader, Object))
        {
            return nullptr;
        }
        return Object;
    }

    FString Serialize(const TSharedRef<FJsonObject>& Object)
    {
        FString Out;
        const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer = TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Out);
        FJsonSerializer::Serialize(Object, Writer);
        return Out;
    }

    TSharedPtr<FJsonValue> GetPath(const TSharedPtr<FJsonObject>& Root, const FString& DottedPath)
    {
        if (!Root.IsValid() || DottedPath.IsEmpty())
        {
            return nullptr;
        }

        TArray<FString> Segments;
        DottedPath.ParseIntoArray(Segments, TEXT("."), true);

        TSharedPtr<FJsonValue> Current = MakeShared<FJsonValueObject>(Root);
        for (const FString& Segment : Segments)
        {
            if (!Current.IsValid())
            {
                return nullptr;
            }
            if (Current->Type == EJson::Object)
            {
                const TSharedPtr<FJsonObject> Object = Current->AsObject();
                Current = Object.IsValid() ? Object->TryGetField(Segment) : nullptr;
            }
            else if (Current->Type == EJson::Array && Segment.IsNumeric())
            {
                const TArray<TSharedPtr<FJsonValue>>& Array = Current->AsArray();
                const int32 Index = FCString::Atoi(*Segment);
                Current = Array.IsValidIndex(Index) ? Array[Index] : nullptr;
            }
            else
            {
                return nullptr;
            }
        }
        return Current;
    }

    FString GetPathString(const TSharedPtr<FJsonObject>& Root, const FString& DottedPath)
    {
        const TSharedPtr<FJsonValue> Value = GetPath(Root, DottedPath);
        if (!Value.IsValid() || Value->Type == EJson::Null || Value->Type == EJson::Object || Value->Type == EJson::Array)
        {
            return FString();
        }
        return Value->AsString();
    }

    FString SubstituteText(const FString& Text, const TMap<FString, FString>& Texts)
    {
        FString Result = Text;
        for (const TPair<FString, FString>& Pair : Texts)
        {
            Result.ReplaceInline(*FString::Printf(TEXT("{{%s}}"), *Pair.Key), *Pair.Value, ESearchCase::CaseSensitive);
        }
        return Result;
    }

    TSharedPtr<FJsonValue> SubstitutePlaceholders(const TSharedPtr<FJsonValue>& Value, const TMap<FString, FString>& Texts, const TMap<FString, double>& Numbers)
    {
        if (!Value.IsValid())
        {
            return Value;
        }

        switch (Value->Type)
        {
        case EJson::String:
        {
            const FString Source = Value->AsString();
            for (const TPair<FString, double>& Pair : Numbers)
            {
                const FString Token = FString::Printf(TEXT("{{%s}}"), *Pair.Key);
                if (Source.Equals(Token, ESearchCase::CaseSensitive))
                {
                    return MakeShared<FJsonValueNumber>(Pair.Value);
                }
            }

            FString Result = SubstituteText(Source, Texts);
            for (const TPair<FString, double>& Pair : Numbers)
            {
                Result.ReplaceInline(*FString::Printf(TEXT("{{%s}}"), *Pair.Key), *FString::Printf(TEXT("%.0f"), Pair.Value), ESearchCase::CaseSensitive);
            }
            return MakeShared<FJsonValueString>(Result);
        }
        case EJson::Array:
        {
            TArray<TSharedPtr<FJsonValue>> Items;
            for (const TSharedPtr<FJsonValue>& Item : Value->AsArray())
            {
                Items.Add(SubstitutePlaceholders(Item, Texts, Numbers));
            }
            return MakeShared<FJsonValueArray>(Items);
        }
        case EJson::Object:
        {
            TSharedRef<FJsonObject> Copy = MakeShared<FJsonObject>();
            for (const TPair<FString, TSharedPtr<FJsonValue>>& Field : Value->AsObject()->Values)
            {
                Copy->SetField(Field.Key, SubstitutePlaceholders(Field.Value, Texts, Numbers));
            }
            return MakeShared<FJsonValueObject>(Copy);
        }
        default:
            return Value;
        }
    }

    bool ContainsPlaceholder(const TSharedPtr<FJsonValue>& Value, const FString& Name)
    {
        if (!Value.IsValid())
        {
            return false;
        }
        const FString Token = FString::Printf(TEXT("{{%s}}"), *Name);
        switch (Value->Type)
        {
        case EJson::String:
            return Value->AsString().Contains(Token, ESearchCase::CaseSensitive);
        case EJson::Array:
            for (const TSharedPtr<FJsonValue>& Item : Value->AsArray())
            {
                if (ContainsPlaceholder(Item, Name))
                {
                    return true;
                }
            }
            return false;
        case EJson::Object:
            for (const TPair<FString, TSharedPtr<FJsonValue>>& Field : Value->AsObject()->Values)
            {
                if (ContainsPlaceholder(Field.Value, Name))
                {
                    return true;
                }
            }
            return false;
        default:
            return false;
        }
    }

    FString ExtractObjectText(const FString& Text)
    {
        const int32 Start = Text.Find(TEXT("{"));
        if (Start == INDEX_NONE)
        {
            return FString();
        }

        int32 Depth = 0;
        bool bInString = false;
        bool bEscaped = false;
        for (int32 Index = Start; Index < Text.Len(); ++Index)
        {
            const TCHAR C = Text[Index];
            if (bInString)
            {
                if (bEscaped)
                {
                    bEscaped = false;
                }
                else if (C == TEXT('\\'))
                {
                    bEscaped = true;
                }
                else if (C == TEXT('"'))
                {
                    bInString = false;
                }
                continue;
            }
            if (C == TEXT('"'))
            {
                bInString = true;
            }
            else if (C == TEXT('{'))
            {
                ++Depth;
            }
            else if (C == TEXT('}'))
            {
                if (--Depth == 0)
                {
                    return Text.Mid(Start, Index - Start + 1);
                }
            }
        }
        return FString();
    }

    FString DescribeApiError(const FString& Body)
    {
        const TSharedPtr<FJsonObject> Root = Parse(Body);
        if (Root.IsValid())
        {
            for (const TCHAR* Path : { TEXT("error.message"), TEXT("error"), TEXT("message"), TEXT("detail") })
            {
                const FString Message = GetPathString(Root, Path);
                if (!Message.IsEmpty())
                {
                    return Message;
                }
            }
        }
        FString Short = Body.TrimStartAndEnd();
        if (Short.Len() > 300)
        {
            Short = Short.Left(300) + TEXT("...");
        }
        return Short;
    }
}
