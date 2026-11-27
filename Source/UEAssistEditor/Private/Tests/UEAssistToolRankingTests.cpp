#include "AI/UEAssistAgent.h"
#include "AI/UEAssistToolRanking.h"
#include "Extension/UEAssistExtension.h"
#include "Misc/AutomationTest.h"
#include "Tools/UEAssistAgentTools.h"
#include "Tools/UEAssistToolRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
    constexpr EAutomationTestFlags RankingTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter;

    FString RankingTerms(const FString& Text)
    {
        return FString::Join(UEAssist::ToolRanking::Tokenize(Text), TEXT(" "));
    }

    FUEAssistAgentToolSpec RankingSpec(const TCHAR* Name, const TCHAR* Description, const TCHAR* ParamName = nullptr, const TCHAR* ParamDescription = nullptr, TArray<FString> Enum = {})
    {
        FUEAssistAgentToolSpec Spec;
        Spec.Name = Name;
        Spec.Description = Description;
        if (ParamName)
        {
            FUEAssistToolParam Param;
            Param.Name = ParamName;
            Param.Type = TEXT("string");
            Param.Description = ParamDescription ? ParamDescription : TEXT("");
            Param.Enum = MoveTemp(Enum);
            Spec.Params.Add(Param);
        }
        return Spec;
    }

    // Twelve synthetic tools: the two core tools, a level tool and nine unrelated actions.
    TArray<FUEAssistAgentToolSpec> RankingCatalog()
    {
        return {
            RankingSpec(TEXT("get_level_info"), TEXT("Current level summary.")),
            RankingSpec(TEXT("list_actors"), TEXT("Actors of the level, filtered by label."), TEXT("filter"), TEXT("Part of a label.")),
            RankingSpec(TEXT("get_actor"), TEXT("One actor with its properties."), TEXT("actor"), TEXT("Actor label.")),
            RankingSpec(TEXT("paint_wall"), TEXT("Paints a wall with a color."), TEXT("color"), TEXT("Paint color.")),
            RankingSpec(TEXT("plant_tree"), TEXT("Plants trees in a forest."), TEXT("species"), TEXT("Tree species."), { TEXT("oak"), TEXT("pine") }),
            RankingSpec(TEXT("dig_hole"), TEXT("Digs a hole in the ground."), TEXT("depth"), TEXT("Hole depth.")),
            RankingSpec(TEXT("build_bridge"), TEXT("Builds a bridge over a river.")),
            RankingSpec(TEXT("light_fire"), TEXT("Lights a campfire.")),
            RankingSpec(TEXT("fill_lake"), TEXT("Fills a lake with water.")),
            RankingSpec(TEXT("sing_song"), TEXT("Sings a song.")),
            RankingSpec(TEXT("fly_kite"), TEXT("Flies a kite in the wind.")),
            RankingSpec(TEXT("bake_bread"), TEXT("Bakes bread in an oven.")),
        };
    }

    FString RankingNames(const TArray<FUEAssistAgentToolSpec>& Selection)
    {
        return FString::JoinBy(Selection, TEXT(" "), [](const FUEAssistAgentToolSpec& Spec) { return Spec.Name; });
    }

    bool RankingHas(const TArray<FUEAssistAgentToolSpec>& Selection, const TCHAR* Name)
    {
        return Selection.ContainsByPredicate([Name](const FUEAssistAgentToolSpec& Spec) { return Spec.Name == Name; });
    }

    FUEAssistAgentStep RankingStep(const TCHAR* Thought, const TCHAR* Tool, const TCHAR* Observation)
    {
        FUEAssistAgentStep Step;
        Step.Thought = Thought;
        Step.Tool = Tool;
        Step.Args = MakeShared<FJsonObject>();
        Step.Observation = Observation;
        return Step;
    }
}

// Terms: snake_case, CamelCase, acronyms, digits, accents, typographic punctuation, stop words, plurals and endings.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistToolRankingTokenizeTest, "UEAssist.ToolRanking.Tokenize", RankingTestFlags)
bool FUEAssistToolRankingTokenizeTest::RunTest(const FString& Parameters)
{
    TestEqual(TEXT("CamelCase"), RankingTerms(TEXT("setActorLocation")), FString(TEXT("set actor locat")));
    TestEqual(TEXT("snake_case"), RankingTerms(TEXT("place_grid")), FString(TEXT("plac grid")));
    TestEqual(TEXT("Acronym"), RankingTerms(TEXT("XMLParser")), FString(TEXT("xml pars")));
    TestEqual(TEXT("Digits split, short pieces dropped"), RankingTerms(TEXT("RelativeScale3D Texture2D")), FString(TEXT("relati scal textur")));
    TestEqual(TEXT("English stop words"), RankingTerms(TEXT("the light of the level")), FString(TEXT("light level")));
    TestEqual(TEXT("French stop words and accents"), RankingTerms(TEXT("les lumières du niveau")), FString(TEXT("lumier niveau")));
    TestEqual(TEXT("Typographic apostrophe and guillemets"), RankingTerms(TEXT("l’intensité « Échelle »")), FString(TEXT("intens echell")));
    TestEqual(TEXT("One stem for the forms of a word"), RankingTerms(TEXT("delete deleted deletes deletion")), FString(TEXT("delet delet delet delet")));
    TestEqual(TEXT("Plurals"), RankingTerms(TEXT("properties property classes class niveaux")), FString(TEXT("proper proper class class niveau")));
    TestEqual(TEXT("French verb forms"), RankingTerms(TEXT("créer crée créé créez")), FString(TEXT("cre cre cre cre")));
    TestEqual(TEXT("French and English cognates share a prefix"), RankingTerms(TEXT("intensity directional directionnelle")), FString(TEXT("intens direct direct")));
    TestTrue(TEXT("Numbers and single letters dropped"), RankingTerms(TEXT("x 5x5 200 a")).IsEmpty());
    return true;
}

// Okapi BM25 against a hand computation; query weights; French glossary.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistToolRankingBm25Test, "UEAssist.ToolRanking.Bm25", RankingTestFlags)
bool FUEAssistToolRankingBm25Test::RunTest(const FString& Parameters)
{
    namespace Ranking = UEAssist::ToolRanking;
    // "red appl" (2 terms) and "green appl appl" (3 terms): average length 2.5.
    const Ranking::FBm25Index Index = Ranking::BuildIndex({ TEXT("red apple"), TEXT("green apple apple") });
    TestTrue(TEXT("Index statistics"), FMath::IsNearlyEqual(Index.AverageLength, 2.5) && Index.DocumentCounts.FindRef(TEXT("appl")) == 2);

    TMap<FString, double> Query;
    Query.Add(TEXT("red"), 1.0);
    TArray<double> Scores = Ranking::Score(Index, Query);
    // idf = ln(1 + (2 - 1 + 0.5) / (1 + 0.5)) = ln 2; tf part = 1 * 2.2 / (1 + 1.2 * (1 - 0.75 + 0.75 * 2 / 2.5)) = 2.2 / 2.02.
    TestTrue(FString::Printf(TEXT("BM25 value (%f)"), Scores[0]), FMath::IsNearlyEqual(Scores[0], FMath::Loge(2.0) * 2.2 / 2.02, 1e-9));
    TestTrue(TEXT("Absent term scores 0"), Scores[1] == 0.0);
    Query.Add(TEXT("red"), 0.5);
    TestTrue(TEXT("Query weight scales the score"), FMath::IsNearlyEqual(Ranking::Score(Index, Query)[0], 0.5 * FMath::Loge(2.0) * 2.2 / 2.02, 1e-9));

    Query.Reset();
    Query.Add(TEXT("appl"), 1.0);
    Scores = Ranking::Score(Index, Query);
    // A term found in every document keeps a positive IDF (ln 1.2); 2 occurrences in 3 terms beat 1 in 2.
    TestTrue(TEXT("Common term still counts"), FMath::IsNearlyEqual(Scores[0], FMath::Loge(1.2) * 2.2 / 2.02, 1e-9));
    TestTrue(TEXT("Saturated term frequency, length normalization"), FMath::IsNearlyEqual(Scores[1], FMath::Loge(1.2) * 4.4 / 3.38, 1e-9) && Scores[1] > Scores[0]);

    const TMap<FString, double> French = Ranking::BuildQuery(TEXT("Supprime la lumière"), TEXT("level light"));
    TestTrue(TEXT("French word adds its English term"), French.FindRef(TEXT("delet")) == 1.0);
    TestTrue(TEXT("Goal weight wins over a step weight"), French.FindRef(TEXT("light")) == 1.0);
    TestTrue(TEXT("Step term at StepWeight"), French.FindRef(TEXT("level")) == Ranking::StepWeight);
    return true;
}

// Budget: all tools online, for large or reliable models; otherwise N * odds(p) / odds(0.75), at least 6, monotone.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistToolRankingBudgetTest, "UEAssist.ToolRanking.Budget", RankingTestFlags)
bool FUEAssistToolRankingBudgetTest::RunTest(const FString& Parameters)
{
    namespace Ranking = UEAssist::ToolRanking;
    const FUEAssistModelProfile Unknown;
    TestEqual(TEXT("Uncalibrated (p = 0.5): 20 * 1 / 3 -> 7"), Ranking::ToolBudget(20, false, Unknown), 7);
    TestEqual(TEXT("Online: every tool"), Ranking::ToolBudget(20, true, Unknown), 20);
    TestEqual(TEXT("Small catalog untouched"), Ranking::ToolBudget(5, false, Unknown), 5);
    FUEAssistModelProfile Large;
    Large.Billions = 30.0;
    TestEqual(TEXT("Large model: every tool"), Ranking::ToolBudget(20, false, Large), 20);
    FUEAssistModelProfile Calibrated;
    Calibrated.bCalibrated = true;
    Calibrated.ToolTrials = 2;
    Calibrated.ToolPasses = 2;
    TestEqual(TEXT("2/2 tool probes (0.75): every tool"), Ranking::ToolBudget(20, false, Calibrated), 20);
    Calibrated.ToolPasses = 0;
    TestEqual(TEXT("0/2 tool probes: floor of 6"), Ranking::ToolBudget(20, false, Calibrated), 6);

    // Monotone in the measured reliability and continuous at the threshold (8/10 -> 9/12 = 0.75).
    const int32 Expected[] = { 6, 6, 6, 6, 6, 7, 10, 14, 20, 20, 20 };
    FUEAssistModelProfile Learned;
    Learned.ToolTrials = 10;
    for (int32 Passes = 0; Passes <= 10; ++Passes)
    {
        Learned.ToolPasses = Passes;
        TestEqual(*FString::Printf(TEXT("%d/10 tool trials"), Passes), Ranking::ToolBudget(20, false, Learned), Expected[Passes]);
    }
    return true;
}

// Selection on a synthetic catalog: core, ranking, catalog order, ties, union over the steps, pins, no-signal fallback.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistToolRankingSelectTest, "UEAssist.ToolRanking.Select", RankingTestFlags)
bool FUEAssistToolRankingSelectTest::RunTest(const FString& Parameters)
{
    namespace Ranking = UEAssist::ToolRanking;
    const TArray<FUEAssistAgentToolSpec> All = RankingCatalog();
    const FString Goal = TEXT("Plant a forest of trees near the river");
    const TArray<FUEAssistAgentStep> NoSteps;

    // 2 core + 4 ranked: plant_tree and build_bridge match, get_level_info and paint_wall fill by catalog order.
    const TArray<FUEAssistAgentToolSpec> First = Ranking::Select(All, Goal, NoSteps, 6);
    TestEqual(TEXT("Core, best tools, ties by catalog order"), RankingNames(First), FString(TEXT("get_level_info list_actors get_actor paint_wall plant_tree build_bridge")));
    TestEqual(TEXT("Deterministic"), RankingNames(Ranking::Select(All, Goal, NoSteps, 6)), RankingNames(First));

    TArray<FUEAssistAgentStep> Steps;
    Steps.Add(RankingStep(TEXT("Water is needed first."), TEXT("get_actor"), TEXT("The lake is empty.")));
    const TArray<FUEAssistAgentToolSpec> Second = Ranking::Select(All, Goal, Steps, 6);
    TestEqual(TEXT("The latest step brings a tool"), RankingNames(Second), FString(TEXT("get_level_info list_actors get_actor paint_wall plant_tree build_bridge fill_lake")));
    Steps.Add(RankingStep(TEXT("Done."), TEXT("list_actors"), TEXT("Nothing else.")));
    TestEqual(TEXT("A tool once shown stays"), RankingNames(Ranking::Select(All, Goal, Steps, 6)), RankingNames(Second));

    TArray<FUEAssistAgentStep> Called;
    Called.Add(RankingStep(TEXT("Ok."), TEXT("bake_bread"), TEXT("Done.")));
    TestTrue(TEXT("A called tool stays in the schema"), RankingHas(Ranking::Select(All, Goal, Called, 6), TEXT("bake_bread")));
    TArray<FUEAssistAgentStep> Named;
    Named.Add(RankingStep(TEXT("Look."), TEXT("get_actor"), TEXT("Try fly_kite next.")));
    TestTrue(TEXT("A tool named in an observation is shown"), RankingHas(Ranking::Select(All, Goal, Named, 6), TEXT("fly_kite")));

    TestEqual(TEXT("No signal: every tool"), Ranking::Select(All, TEXT("xyzzy plugh"), NoSteps, 6).Num(), All.Num());
    TestEqual(TEXT("Budget >= N: every tool"), Ranking::Select(All, Goal, NoSteps, All.Num()).Num(), All.Num());
    return true;
}

// Real catalog (built-in and level tools, no model): French and English requests keep their tool; the default policy.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUEAssistToolRankingCatalogTest, "UEAssist.ToolRanking.Catalog", RankingTestFlags)
bool FUEAssistToolRankingCatalogTest::RunTest(const FString& Parameters)
{
    namespace Ranking = UEAssist::ToolRanking;
    const FUEAssistAgentTools Tools(MakeShared<FUEAssistToolRegistry>());
    const TArray<FUEAssistAgentToolSpec>& All = Tools.GetSpecs();
    const int32 Budget = Ranking::ToolBudget(All.Num(), false, FUEAssistModelProfile());
    TestTrue(FString::Printf(TEXT("An uncalibrated local model sees fewer tools (%d of %d)"), Budget, All.Num()), Budget < All.Num());

    struct FCase
    {
        const TCHAR* Goal;
        const TCHAR* Tool;
    };
    const FCase Cases[] = {
        { TEXT("Place une grille de 5x5 cubes espacés de 3 m"), TEXT("place_grid") },
        { TEXT("Disperse 50 rochers dans un rayon de 30 m"), TEXT("scatter_shapes") },
        { TEXT("Supprime la lumière Sun"), TEXT("delete_actor") },
        { TEXT("Set the intensity of the directional light named Sun to 8."), TEXT("set_property") },
        { TEXT("Crée un sol de 20 m et un éclairage coucher de soleil"), TEXT("setup_lighting") },
        { TEXT("Sauvegarde le niveau"), TEXT("save_current_level") },
    };
    const TArray<FUEAssistAgentStep> NoSteps;
    for (const FCase& Case : Cases)
    {
        const TArray<FUEAssistAgentToolSpec> Selected = Ranking::Select(All, Case.Goal, NoSteps, Budget);
        TestTrue(FString::Printf(TEXT("%s -> %s (%s)"), Case.Goal, Case.Tool, *RankingNames(Selected)),
            RankingHas(Selected, Case.Tool) && RankingHas(Selected, TEXT("list_actors")) && RankingHas(Selected, TEXT("get_actor")) && Selected.Num() == Budget);
    }
    const TArray<FUEAssistAgentToolSpec> Grid = Ranking::Select(All, Cases[0].Goal, NoSteps, Budget);
    TestTrue(TEXT("Shorter instructions"), UEAssist::Agent::BuildInstructions(Grid, 15).Len() < UEAssist::Agent::BuildInstructions(All, 15).Len());
    const TSharedRef<FJsonObject> Schema = UEAssist::Agent::BuildStepSchema(Grid, false);
    TestEqual(TEXT("One schema variant per selected tool + final_answer"),
        Schema->GetObjectField(TEXT("properties"))->GetObjectField(TEXT("action"))->GetArrayField(TEXT("anyOf")).Num(), Grid.Num() + 1);

    const TSharedRef<IUEAssistAgentPolicy> Policy = UEAssist::Extensions::GetAgentPolicy();
    if (Policy->GetName() != TEXT("default"))
    {
        AddInfo(TEXT("Une extension fournit la politique d'agent : test de la politique intégrée ignoré."));
        return true;
    }
    FUEAssistAgentContext Context;
    Context.Goal = Cases[0].Goal;
    Context.bOnline = true;
    TestEqual(TEXT("Default policy, online: every tool"), Policy->SelectTools(Context, All).Num(), All.Num());
    Context.bOnline = false;
    Context.Profile.Billions = 30.0;
    TestEqual(TEXT("Default policy, large local model: every tool"), Policy->SelectTools(Context, All).Num(), All.Num());
    Context.Profile.Billions = 4.0;
    const TArray<FUEAssistAgentToolSpec> Weak = Policy->SelectTools(Context, All);
    TestTrue(TEXT("Default policy, weak local model: relevant tools only"), Weak.Num() == Budget && RankingHas(Weak, TEXT("place_grid")));
    return true;
}

#endif
