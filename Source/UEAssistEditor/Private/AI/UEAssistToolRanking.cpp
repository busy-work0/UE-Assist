#include "AI/UEAssistToolRanking.h"

namespace UEAssist::ToolRanking
{
    namespace
    {
        // U+00C0..U+00FF without accents; ' ' marks the multiplication and division signs (separators).
        const TCHAR* const RankLatin1 = TEXT("AAAAAAACEEEEIIIIDNOOOOO OUUUUYTsaaaaaaaceeeeiiiidnooooo ouuuuyty");

        // Appends the accent-free form of C to Out; false when C separates words.
        bool RankFold(TCHAR C, FString& Out)
        {
            const uint32 Code = static_cast<uint32>(C);
            if (Code < 0x80)
            {
                if (!FChar::IsAlnum(C))
                {
                    return false;
                }
                Out.AppendChar(C);
                return true;
            }
            // Latin-1 punctuation and symbols (nbsp, guillemets, degree), general punctuation (typographic apostrophe and
            // quotes, dashes, ellipsis), CJK punctuation, halves of emoji.
            if (Code < 0xC0 || (Code >= 0x2000 && Code <= 0x206F) || (Code >= 0x3000 && Code <= 0x303F) || (Code >= 0xD800 && Code <= 0xDFFF))
            {
                return false;
            }
            if (Code <= 0xFF)
            {
                const TCHAR Plain = RankLatin1[Code - 0xC0];
                if (Plain == TEXT(' '))
                {
                    return false;
                }
                Out.AppendChar(Plain);
                if (Code == 0xC6 || Code == 0xE6)
                {
                    Out.AppendChar(Code == 0xC6 ? TEXT('E') : TEXT('e'));
                }
                return true;
            }
            if (Code == 0x152 || Code == 0x153)
            {
                Out += Code == 0x152 ? TEXT("OE") : TEXT("oe");
                return true;
            }
            Out.AppendChar(C);
            return true;
        }

        // Splits a run of letters and digits at camelCase, acronym (XMLParser) and letter/digit boundaries, lowercased.
        void RankSplit(const FString& Run, TArray<FString>& Out)
        {
            int32 Start = 0;
            for (int32 Index = 1; Index <= Run.Len(); ++Index)
            {
                bool bCut = Index == Run.Len();
                if (!bCut)
                {
                    const TCHAR Previous = Run[Index - 1];
                    const TCHAR Current = Run[Index];
                    const bool bNextLower = Index + 1 < Run.Len() && FChar::IsLower(Run[Index + 1]);
                    bCut = (FChar::IsLower(Previous) && FChar::IsUpper(Current))
                        || (FChar::IsUpper(Previous) && FChar::IsUpper(Current) && bNextLower)
                        || FChar::IsDigit(Previous) != FChar::IsDigit(Current);
                }
                if (bCut)
                {
                    Out.Add(Run.Mid(Start, Index - Start).ToLower());
                    Start = Index;
                }
            }
        }

        const TSet<FString>& RankStopWords()
        {
            static const TSet<FString> Words = []()
            {
                TArray<FString> List;
                FString(TEXT(
                    "a an and are as at be but by can could do does each for from how if in into is it its just me my no not of on or "
                    "please so some than that the then there these this those to use using we what which with would you your "
                    "au aux avec ce ces cet cette dans de des du elle en est et il je la le les leur leurs lui ma mes moi mon ne nous "
                    "ou par pas plus pour qu que qui sa se ses son sur ta tes toi ton tous tout toute toutes tu un une vous fais faire "
                    "peux svp stp merci")).ParseIntoArrayWS(List);
                TSet<FString> Set;
                Set.Append(List);
                return Set;
            }();
            return Words;
        }

        // Stem of a French (or English) editor word -> stems of the English words used by the tool texts.
        const TMap<FString, TArray<FString>>& RankGlossary()
        {
            static const TMap<FString, TArray<FString>> Glossary = []()
            {
                static const TCHAR* const Pairs[][2] = {
                    { TEXT("lumiere"), TEXT("light") }, { TEXT("lampe"), TEXT("light") }, { TEXT("eclairage"), TEXT("lighting") },
                    { TEXT("niveau"), TEXT("level") }, { TEXT("carte"), TEXT("level") }, { TEXT("map"), TEXT("level") }, { TEXT("scene"), TEXT("level") },
                    { TEXT("acteur"), TEXT("actor") }, { TEXT("objet"), TEXT("actor") },
                    { TEXT("supprimer"), TEXT("delete") }, { TEXT("effacer"), TEXT("delete") }, { TEXT("enlever"), TEXT("delete") },
                    { TEXT("retirer"), TEXT("delete") }, { TEXT("detruire"), TEXT("delete") }, { TEXT("remove"), TEXT("delete") }, { TEXT("erase"), TEXT("delete") },
                    { TEXT("deplacer"), TEXT("move") }, { TEXT("bouger"), TEXT("move") }, { TEXT("tourner"), TEXT("rotate") }, { TEXT("pivoter"), TEXT("rotate") },
                    { TEXT("echelle"), TEXT("scale") }, { TEXT("agrandir"), TEXT("scale") }, { TEXT("retrecir"), TEXT("scale") }, { TEXT("resize"), TEXT("scale") },
                    { TEXT("taille"), TEXT("size") }, { TEXT("propriete"), TEXT("property") }, { TEXT("parametre"), TEXT("property") }, { TEXT("valeur"), TEXT("value") },
                    { TEXT("regler"), TEXT("set") }, { TEXT("changer"), TEXT("set") }, { TEXT("modifier"), TEXT("set") }, { TEXT("mettre"), TEXT("set") },
                    { TEXT("fichier"), TEXT("file") }, { TEXT("dossier"), TEXT("folder") }, { TEXT("lire"), TEXT("read") }, { TEXT("lis"), TEXT("read") },
                    { TEXT("grille"), TEXT("grid") }, { TEXT("ligne"), TEXT("row") }, { TEXT("rangee"), TEXT("row") }, { TEXT("colonne"), TEXT("column") },
                    { TEXT("espacement"), TEXT("spacing") }, { TEXT("sol"), TEXT("floor") }, { TEXT("plancher"), TEXT("floor") },
                    { TEXT("brouillard"), TEXT("fog") }, { TEXT("ciel"), TEXT("sky") }, { TEXT("soleil"), TEXT("sun") }, { TEXT("nuit"), TEXT("night") },
                    { TEXT("jour"), TEXT("day") }, { TEXT("coucher"), TEXT("sunset") },
                    { TEXT("disperser"), TEXT("scatter") }, { TEXT("eparpiller"), TEXT("scatter") }, { TEXT("repartir"), TEXT("scatter") }, { TEXT("aleatoire"), TEXT("random") },
                    { TEXT("rocher"), TEXT("rock") }, { TEXT("pierre"), TEXT("rock") }, { TEXT("foret"), TEXT("forest") }, { TEXT("arbre"), TEXT("forest") },
                    { TEXT("rayon"), TEXT("radius") }, { TEXT("poser"), TEXT("place") }, { TEXT("spawn"), TEXT("place") }, { TEXT("ajouter"), TEXT("place") },
                    { TEXT("creer"), TEXT("create") }, { TEXT("generer"), TEXT("create") }, { TEXT("sauvegarder"), TEXT("save") }, { TEXT("enregistrer"), TEXT("save") },
                    { TEXT("ia"), TEXT("ai") }, { TEXT("sable"), TEXT("sandbox") }, { TEXT("afficher"), TEXT("show") }, { TEXT("executer"), TEXT("run") },
                    { TEXT("lancer"), TEXT("run") }, { TEXT("maillage"), TEXT("mesh") }, { TEXT("forme"), TEXT("shape") }, { TEXT("brightness"), TEXT("intensity") },
                };
                TMap<FString, TArray<FString>> Map;
                for (const auto& Pair : Pairs)
                {
                    Map.FindOrAdd(Stem(Pair[0])).AddUnique(Stem(Pair[1]));
                }
                return Map;
            }();
            return Glossary;
        }

        // Adds the tool names found as whole words (letters, digits, '_') in Text.
        void RankMentioned(const FString& Text, const TSet<FString>& Names, TSet<FString>& Out)
        {
            FString Word;
            auto Flush = [&Word, &Names, &Out]()
            {
                if (Word.Len() > 2 && Names.Contains(Word))
                {
                    Out.Add(Word);
                }
                Word.Reset();
            };
            for (const TCHAR C : Text)
            {
                if (FChar::IsAlnum(C) || C == TEXT('_'))
                {
                    Word.AppendChar(C);
                }
                else
                {
                    Flush();
                }
            }
            Flush();
        }

        // Always shown: the tools that look before acting (final_answer is added by the agent itself).
        bool RankIsCore(const FString& Name)
        {
            return Name == TEXT("list_actors") || Name == TEXT("get_actor");
        }
    }

    FString Stem(const FString& Word)
    {
        FString Term = Word;
        if (Term.Len() <= 3)
        {
            return Term;
        }
        // One plural: properties -> property, niveaux -> niveau, lights -> light (class keeps its s).
        if (Term.Len() > 4 && Term.EndsWith(TEXT("ies"), ESearchCase::CaseSensitive))
        {
            Term = Term.LeftChop(3) + TEXT("y");
        }
        else if (Term.Len() > 4 && Term.EndsWith(TEXT("ux"), ESearchCase::CaseSensitive))
        {
            Term.LeftChopInline(1);
        }
        else if (Term.EndsWith(TEXT("s"), ESearchCase::CaseSensitive) && !Term.EndsWith(TEXT("ss"), ESearchCase::CaseSensitive))
        {
            Term.LeftChopInline(1);
        }
        // One ending, keeping at least three letters: deletion, deleted, delete -> delet; supprimer, supprime -> supprim.
        for (const TCHAR* Ending : { TEXT("ement"), TEXT("ment"), TEXT("ing"), TEXT("ion"), TEXT("ed"), TEXT("er"), TEXT("ez"), TEXT("e") })
        {
            const int32 Length = FCString::Strlen(Ending);
            if (Term.Len() - Length >= 3 && Term.EndsWith(Ending, ESearchCase::CaseSensitive))
            {
                Term.LeftChopInline(Length);
                break;
            }
        }
        // Prefix: intensite / intensity -> intens, directionnel / directional -> direct, materiau / material -> materi.
        return Term.Left(MaxStemChars);
    }

    TArray<FString> Tokenize(const FString& Text)
    {
        TArray<FString> Terms;
        TArray<FString> Words;
        FString Run;
        const TSet<FString>& StopWords = RankStopWords();
        auto Flush = [&Terms, &Words, &Run, &StopWords]()
        {
            if (Run.IsEmpty())
            {
                return;
            }
            Words.Reset();
            RankSplit(Run, Words);
            for (const FString& Word : Words)
            {
                // Single letters (x, y, z, e.g.), numbers and stop words carry no tool meaning.
                if (Word.Len() >= 2 && !FChar::IsDigit(Word[0]) && !StopWords.Contains(Word))
                {
                    Terms.Add(Stem(Word));
                }
            }
            Run.Reset();
        };
        for (const TCHAR C : Text)
        {
            if (!RankFold(C, Run))
            {
                Flush();
            }
        }
        Flush();
        return Terms;
    }

    FString DocumentText(const FUEAssistAgentToolSpec& Tool)
    {
        // The name twice: the most specific words of a tool weigh more (a light field weight, as in BM25F).
        FString Text = Tool.Name + TEXT("\n") + Tool.Name + TEXT("\n") + Tool.Description;
        for (const FUEAssistToolParam& Param : Tool.Params)
        {
            Text += TEXT("\n") + Param.Name + TEXT(" ") + Param.Description;
            for (const FString& Value : Param.Enum)
            {
                Text += TEXT(" ") + Value;
            }
        }
        return Text;
    }

    FBm25Index BuildIndex(const TArray<FString>& Documents)
    {
        FBm25Index Index;
        int64 Total = 0;
        for (const FString& Document : Documents)
        {
            const TArray<FString> Terms = Tokenize(Document);
            TMap<FString, int32>& Frequencies = Index.Frequencies.AddDefaulted_GetRef();
            for (const FString& Term : Terms)
            {
                ++Frequencies.FindOrAdd(Term);
            }
            for (const auto& Pair : Frequencies)
            {
                ++Index.DocumentCounts.FindOrAdd(Pair.Key);
            }
            Index.Lengths.Add(Terms.Num());
            Total += Terms.Num();
        }
        Index.AverageLength = Documents.Num() > 0 ? static_cast<double>(Total) / Documents.Num() : 0.0;
        return Index;
    }

    TMap<FString, double> BuildQuery(const FString& Goal, const FString& StepText)
    {
        TMap<FString, double> Query;
        for (const FString& Term : Tokenize(StepText))
        {
            Query.Add(Term, StepWeight);
        }
        // The goal's terms replace a lower step weight.
        for (const FString& Term : Tokenize(Goal))
        {
            Query.Add(Term, 1.0);
        }
        TArray<TPair<FString, double>> Translated;
        for (const auto& Term : Query)
        {
            if (const TArray<FString>* English = RankGlossary().Find(Term.Key))
            {
                for (const FString& Word : *English)
                {
                    Translated.Emplace(Word, Term.Value);
                }
            }
        }
        for (const TPair<FString, double>& Term : Translated)
        {
            double& Weight = Query.FindOrAdd(Term.Key);
            Weight = FMath::Max(Weight, Term.Value);
        }
        return Query;
    }

    TArray<double> Score(const FBm25Index& Index, const TMap<FString, double>& Query)
    {
        const int32 Count = Index.Frequencies.Num();
        TArray<double> Scores;
        Scores.Init(0.0, Count);
        const double AverageLength = FMath::Max(Index.AverageLength, 1.0);
        for (const auto& Term : Query)
        {
            const int32* Containing = Index.DocumentCounts.Find(Term.Key);
            if (!Containing || Term.Value <= 0.0)
            {
                continue;
            }
            // Non-negative IDF (as in Lucene): a term found in most tools still counts a little, never against a tool.
            const double Idf = FMath::Loge(1.0 + (Count - *Containing + 0.5) / (*Containing + 0.5));
            for (int32 Document = 0; Document < Count; ++Document)
            {
                if (const int32* Frequency = Index.Frequencies[Document].Find(Term.Key))
                {
                    const double Norm = Bm25K1 * (1.0 - Bm25B + Bm25B * Index.Lengths[Document] / AverageLength);
                    Scores[Document] += Term.Value * Idf * (*Frequency * (Bm25K1 + 1.0)) / (*Frequency + Norm);
                }
            }
        }
        return Scores;
    }

    int32 ToolBudget(int32 NumTools, bool bOnline, const FUEAssistModelProfile& Profile)
    {
        const double Reliability = Profile.ToolReliability();
        if (bOnline || NumTools <= MinTools || Profile.SizeClass() == TEXT("large") || Reliability >= FullCatalogReliability)
        {
            return NumTools;
        }
        // k = N * odds(p) / odds(p*) (see the header): same chance of a right choice as a trusted model with every tool.
        const double Ratio = (Reliability / (1.0 - Reliability)) / (FullCatalogReliability / (1.0 - FullCatalogReliability));
        // The epsilon keeps an exact product (9 * 1/3) from rounding up one tool too many.
        return FMath::Clamp(FMath::CeilToInt32(NumTools * Ratio - 1e-9), MinTools, NumTools);
    }

    TArray<FUEAssistAgentToolSpec> Select(const TArray<FUEAssistAgentToolSpec>& All, const FString& Goal, const TArray<FUEAssistAgentStep>& Steps, int32 Budget)
    {
        if (Budget >= All.Num())
        {
            return All;
        }
        TSet<FString> Names;
        TSet<FString> Keep;
        TArray<FString> Documents;
        int32 CoreCount = 0;
        for (const FUEAssistAgentToolSpec& Tool : All)
        {
            Names.Add(Tool.Name);
            Documents.Add(DocumentText(Tool));
            if (RankIsCore(Tool.Name))
            {
                Keep.Add(Tool.Name);
                ++CoreCount;
            }
        }
        // Tools the run already relies on stay: the transcript never shows a call or a hint the schema forbids.
        RankMentioned(Goal, Names, Keep);
        for (const FUEAssistAgentStep& Step : Steps)
        {
            if (Names.Contains(Step.Tool))
            {
                Keep.Add(Step.Tool);
            }
            RankMentioned(Step.Thought, Names, Keep);
            RankMentioned(Step.Observation, Names, Keep);
        }
        const FBm25Index Index = BuildIndex(Documents);
        const int32 Ranked = FMath::Max(0, Budget - CoreCount);
        TArray<int32> Order;
        // The goal alone, then the goal with each step: the union only grows, so a tool once shown stays and the
        // instructions change only when a tool is added (prompt cache, plans the model already made).
        for (int32 Position = 0; Position <= Steps.Num(); ++Position)
        {
            const FString StepText = Position == 0 ? FString()
                : Steps[Position - 1].Thought + TEXT("\n") + Steps[Position - 1].Observation.Left(MaxStepChars);
            const TArray<double> Scores = Score(Index, BuildQuery(Goal, StepText));
            if (!Scores.ContainsByPredicate([](double Value) { return Value > 0.0; }))
            {
                // No word of the request matches a tool: nothing to rank on, every tool stays.
                return All;
            }
            Order.Reset();
            for (int32 ToolIndex = 0; ToolIndex < All.Num(); ++ToolIndex)
            {
                Order.Add(ToolIndex);
            }
            Order.Sort([&Scores](int32 First, int32 Second) { return Scores[First] != Scores[Second] ? Scores[First] > Scores[Second] : First < Second; });
            int32 Added = 0;
            for (int32 Rank = 0; Rank < Order.Num() && Added < Ranked; ++Rank)
            {
                const FString& Name = All[Order[Rank]].Name;
                if (!RankIsCore(Name))
                {
                    Keep.Add(Name);
                    ++Added;
                }
            }
        }
        return All.FilterByPredicate([&Keep](const FUEAssistAgentToolSpec& Tool) { return Keep.Contains(Tool.Name); });
    }
}
