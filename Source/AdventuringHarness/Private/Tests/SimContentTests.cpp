// Adventuring - automation tests for SimData loading, unit building and scenarios.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimDebugText.h"
#include "SimFormulas.h"
#include "SimState.h"
#include "SimUnit.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	FString SimDataDir()
	{
		return FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData"));
	}

	bool LoadProjectContent(FAutomationTestBase& Test, FSimContent& OutContent)
	{
		TArray<FString> Errors;
		const bool bLoaded = FSimContentLoader::LoadFromDirectory(SimDataDir(), OutContent, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return bLoaded;
	}

	bool BuildTemplate(FAutomationTestBase& Test, const FSimContent& Content, const TCHAR* TemplateId, FSimUnit& OutUnit)
	{
		const FSimUnitTemplate* Template = Content.FindUnit(FName(TemplateId));
		if (!Template)
		{
			Test.AddError(FString::Printf(TEXT("Missing unit template '%s'"), TemplateId));
			return false;
		}
		TArray<FString> Errors;
		const bool bBuilt = FSimUnitFactory::Build(Content, *Template, 0, OutUnit, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return bBuilt;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimContentLoadsTest, "Adventuring.Sim.Content.ProjectDataLoads", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimContentLoadsTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!LoadProjectContent(*this, Content))
	{
		return false;
	}

	TestTrue(TEXT("Has weapons"), Content.Weapons.Num() >= 8);
	TestTrue(TEXT("Has armor"), Content.Armors.Num() >= 4);
	TestEqual(TEXT("Five classes (the Sorcerer)"), Content.Classes.Num(), 5);
	TestEqual(TEXT("Seven races"), Content.Races.Num(), 7);
	TestNotNull(TEXT("Guardian preset"), Content.FindUnit(TEXT("guardian_warrior")));
	TestNotNull(TEXT("Bandit ambush scenario"), Content.FindScenario(TEXT("bandit_ambush_l1")));

	// Every hero preset spends exactly the point-buy budget.
	for (const TPair<FName, FSimUnitTemplate>& Pair : Content.Units)
	{
		if (Pair.Value.IsHero())
		{
			TestEqual(*FString::Printf(TEXT("%s point buy"), *Pair.Key.ToString()),
				Pair.Value.Attributes.PointBuyTotal(), SimFormulas::PointBuyBudget);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimContentHeroStatsTest, "Adventuring.Sim.Content.HeroStats", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimContentHeroStatsTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!LoadProjectContent(*this, Content))
	{
		return false;
	}

	// Guardian: orc, point buy 15/14/10/13/11/9 -> Might 17. Longsword + shield, chain mail.
	FSimUnit Guardian;
	if (BuildTemplate(*this, Content, TEXT("guardian_warrior"), Guardian))
	{
		TestEqual(TEXT("Guardian Might after race"), Guardian.Attributes.Get(ESimAttribute::Might), 17);
		TestEqual(TEXT("Guardian Presence after race"), Guardian.Attributes.Get(ESimAttribute::Presence), 12);
		TestEqual(TEXT("Guardian HP (doc: 30, + Stalwart 4)"), Guardian.Stats.MaxHP, 34);
		TestEqual(TEXT("Guardian accuracy (doc: +5)"), Guardian.Stats.Accuracy, 5);
		TestEqual(TEXT("Guardian Armor: chain mail 4 + shield 1 + Stalwart 1"), Guardian.Stats.Armor, 6);
		TestEqual(TEXT("Guardian Evasion (doc: 10)"), Guardian.Stats.Evasion, 10);
		TestEqual(TEXT("Guardian speed: 9 + 1.5 - 1.5 m"), Guardian.Stats.Speed, 9.0);
		TestEqual(TEXT("Guardian initiative: +2 - 2"), Guardian.Stats.InitiativeBonus, 0);
		TestEqual(TEXT("Guardian full HP"), Guardian.HP, Guardian.Stats.MaxHP);
	}

	// Berserker: human with the flexible +2 Might / +1 Agility.
	FSimUnit Berserker;
	if (BuildTemplate(*this, Content, TEXT("berserker_warrior"), Berserker))
	{
		TestEqual(TEXT("Berserker Might"), Berserker.Attributes.Get(ESimAttribute::Might), 17);
		TestEqual(TEXT("Berserker Agility"), Berserker.Attributes.Get(ESimAttribute::Agility), 15);
	}

	// Assassin: halfling, Agility 17, Luck 14 -> crit on 19+.
	FSimUnit Assassin;
	if (BuildTemplate(*this, Content, TEXT("assassin_rogue"), Assassin))
	{
		TestEqual(TEXT("Assassin HP (doc: 18)"), Assassin.Stats.MaxHP, 18);
		TestEqual(TEXT("Assassin Evasion: 10 + 3 + 1"), Assassin.Stats.Evasion, 14);
		TestEqual(TEXT("Assassin accuracy: 2 + 3"), Assassin.Stats.Accuracy, 5);
		TestEqual(TEXT("Assassin crit chance"), Assassin.Stats.CritChance, 10);
		TestEqual(TEXT("Assassin speed: small 7.5 + 1.5 m"), Assassin.Stats.Speed, 9.0);
		TestTrue(TEXT("Assassin is Small"), Assassin.Size == ESimSize::Small);
	}

	// Goblin skirmisher matches the doc's worked example (accuracy +4, Armor 1, Evasion 13), as a Minion.
	FSimUnit Goblin;
	if (BuildTemplate(*this, Content, TEXT("goblin_skirmisher"), Goblin))
	{
		TestEqual(TEXT("Goblin HP (minion)"), Goblin.Stats.MaxHP, 1);
		TestEqual(TEXT("Goblin accuracy"), Goblin.Stats.Accuracy, 4);
		TestEqual(TEXT("Goblin Armor"), Goblin.Stats.Armor, 1);
		TestEqual(TEXT("Goblin Evasion"), Goblin.Stats.Evasion, 13);
		TestFalse(TEXT("Goblin is not a hero"), Goblin.bHero);
	}

	// Level override scales HP and proficiency.
	const FSimUnitTemplate* GuardianTemplate = Content.FindUnit(TEXT("guardian_warrior"));
	FSimUnit GuardianL10;
	TArray<FString> Errors;
	if (GuardianTemplate && FSimUnitFactory::Build(Content, *GuardianTemplate, 10, GuardianL10, Errors))
	{
		TestEqual(TEXT("Guardian L10 HP (doc: 111, + Stalwart 13)"), GuardianL10.Stats.MaxHP, 124);
		TestEqual(TEXT("Guardian L10 proficiency"), GuardianL10.Stats.Proficiency, 4);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimContentBadDataTest, "Adventuring.Sim.Content.BadDataIsReported", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimContentBadDataTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	TArray<FString> Errors;

	FSimContentLoader::LoadFromString(TEXT("weapons.json"), TEXT("{ \"weapons\": [ { \"id\": \"club\", \"damage\": \"1q6\" } ] }"), Content, Errors);
	TestEqual(TEXT("Bad dice is one error"), Errors.Num(), 1);
	TestFalse(TEXT("Bad weapon is skipped"), Content.Weapons.Contains(TEXT("club")));

	Errors.Reset();
	FSimContentLoader::LoadFromString(TEXT("weapons.json"),
		TEXT("{ \"weapons\": [ { \"id\": \"a\", \"damage\": \"d4\" }, { \"id\": \"a\", \"damage\": \"d6\" }, { \"id\": \"b\", \"damage\": \"d6\", \"tags\": [\"Sharp\"] } ] }"),
		Content, Errors);
	TestEqual(TEXT("Duplicate id and unknown tag are two errors"), Errors.Num(), 2);

	Errors.Reset();
	FSimContentLoader::LoadFromString(TEXT("weapons.json"), TEXT("{ not json"), Content, Errors);
	TestEqual(TEXT("Broken JSON is one error"), Errors.Num(), 1);

	// A flexible race without its choices fails at build time with a clear message.
	Errors.Reset();
	FSimContentLoader::LoadFromString(TEXT("classes.json"),
		TEXT("{ \"classes\": [ { \"id\": \"warrior\", \"governingAttribute\": \"Might\", \"baseHP\": 21, \"hpGrowth\": 6 } ] }"), Content, Errors);
	FSimContentLoader::LoadFromString(TEXT("races.json"),
		TEXT("{ \"races\": [ { \"id\": \"human\", \"size\": \"Medium\", \"speed\": 6, \"flexibleBonus\": true } ] }"), Content, Errors);
	FSimContentLoader::LoadFromString(TEXT("units.json"),
		TEXT("{ \"units\": [ { \"id\": \"h\", \"class\": \"warrior\", \"race\": \"human\", \"mainHand\": \"a\", \"attributes\": { \"might\": 15, \"agility\": 14, \"wits\": 13, \"spirit\": 12, \"presence\": 10, \"luck\": 8 } } ] }"),
		Content, Errors);
	TestEqual(TEXT("Classes, races and units parse"), Errors.Num(), 0);

	FSimUnit Unit;
	const FSimUnitTemplate* Template = Content.FindUnit(TEXT("h"));
	if (TestNotNull(TEXT("Template loaded"), Template))
	{
		TestFalse(TEXT("Build fails without racePlusTwo / racePlusOne"), FSimUnitFactory::Build(Content, *Template, 0, Unit, Errors));
		TestTrue(TEXT("Error mentions racePlusTwo"), Errors.Num() > 0 && Errors.Last().Contains(TEXT("racePlusTwo")));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimScenarioBuildTest, "Adventuring.Sim.Content.ScenarioBuilds", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimScenarioBuildTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!LoadProjectContent(*this, Content))
	{
		return false;
	}

	FSimState State;
	TArray<FString> Errors;
	const bool bBuilt = FSimScenarioBuilder::Build(Content, TEXT("bandit_ambush_l1"), 42, State, Errors);
	for (const FString& Error : Errors)
	{
		AddError(Error);
	}
	if (!bBuilt)
	{
		return false;
	}

	TestEqual(TEXT("27 m wide (18 characters; playtest 1: maps grew 1.5x)"), State.Grid.WidthMetres(), 27.0);
	TestEqual(TEXT("27 m tall"), State.Grid.HeightMetres(), 27.0);
	TestEqual(TEXT("12 units"), State.Units.Num(), 12);
	TestEqual(TEXT("4 party members"), State.CountLiving(ESimTeam::Party), 4);
	TestEqual(TEXT("8 enemies"), State.CountLiving(ESimTeam::Enemy), 8);

	// Ids are unique and lookups work.
	TSet<int32> Ids;
	for (const FSimUnit& Unit : State.Units)
	{
		TestFalse(*FString::Printf(TEXT("Id %d is unique"), Unit.Id), Ids.Contains(Unit.Id));
		Ids.Add(Unit.Id);
		TestTrue(TEXT("FindUnitAt finds the unit where it stands"), State.FindUnitAt(Unit.Position) == State.FindUnit(Unit.Id));
	}

	// Copies are independent (needed for AI lookahead).
	FSimState Copy = State;
	Copy.Units[0].HP = 0;
	TestTrue(TEXT("Copy doesn't alias the original"), State.Units[0].IsAlive());

	// Same seed, same RNG stream.
	FSimState Again;
	Errors.Reset();
	FSimScenarioBuilder::Build(Content, TEXT("bandit_ambush_l1"), 42, Again, Errors);
	TestEqual(TEXT("Same seed -> same first roll"), Again.CombatRng.RollPercent(), State.CombatRng.RollPercent());

	// Placing a unit on top of another fails.
	FString PlaceError;
	TestEqual(TEXT("Occupied spot is refused"), State.AddUnit(State.Units[0], PlaceError), static_cast<int32>(INDEX_NONE));

	AddInfo(TEXT("\n") + SimDebugText::DrawGrid(State));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimScenarioPlacementTest, "Adventuring.Sim.Content.ScenarioPlacement", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimScenarioPlacementTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!LoadProjectContent(*this, Content))
	{
		return false;
	}

	// Spots in metres ("pos") or by the map's column and row ("at", the middle of that 1.5 m square).
	const FString Json = TEXT(R"json({ "scenarios": [ { "id": "test_placement", "name": "Placement", "map": [ "......", "..#...", "......", "......" ],
		"placements": [ { "unit": "orc_brute", "team": "Enemy", "pos": [ 7.2, 1.1 ] }, { "unit": "guardian_warrior", "team": "Party", "at": [ 0, 3 ] },
			{ "unit": "assassin_rogue", "team": "Party", "pos": [ 2.0, 4.9 ] } ] } ] })json");
	TArray<FString> Errors;
	if (!TestTrue(TEXT("Scenario loads"), FSimContentLoader::LoadFromString(TEXT("scenarios.json"), Json, Content, Errors)))
	{
		for (const FString& Error : Errors) { AddError(Error); }
		return false;
	}
	const FSimScenarioDef* Scenario = Content.FindScenario(FName(TEXT("test_placement")));
	if (!TestNotNull(TEXT("Scenario is there"), Scenario) || !TestEqual(TEXT("Three placements"), Scenario->Placements.Num(), 3))
	{
		return false;
	}
	TestTrue(TEXT("'pos' is metres"), Scenario->Placements[0].Position == FSimPos(7.2, 1.1));
	TestTrue(TEXT("'at' is the middle of a map square"), Scenario->Placements[1].Position == FSimPos(0.75, 5.25));
	TestTrue(TEXT("The project's scenarios still check out"), FSimContentLoader::Validate(Content, Errors));

	// The lineup is loosened a little, the same way for the same seed, and never into a wall or another body.
	FSimState First;
	FSimState Second;
	FSimState Other;
	TestTrue(TEXT("Builds"), FSimScenarioBuilder::Build(Content, Scenario->Id, 11, First, Errors));
	TestTrue(TEXT("Builds again"), FSimScenarioBuilder::Build(Content, Scenario->Id, 11, Second, Errors));
	TestTrue(TEXT("Builds on another seed"), FSimScenarioBuilder::Build(Content, Scenario->Id, 12, Other, Errors));
	bool bSame = First.Units.Num() == Second.Units.Num();
	bool bMoved = false;
	for (int32 Index = 0; Index < First.Units.Num() && Index < Second.Units.Num() && Index < Other.Units.Num(); ++Index)
	{
		const FSimPos Written = Scenario->Placements[Index].Position;
		bSame = bSame && First.Units[Index].Position == Second.Units[Index].Position;
		bMoved = bMoved || First.Units[Index].Position != Other.Units[Index].Position;
		TestTrue(TEXT("Within the loosening of the written spot"), SimGeo::Distance(First.Units[Index].Position, Written) <= FSimScenarioBuilder::LineupJitter + SimGeo::Epsilon);
		TestTrue(TEXT("On clear ground"), First.Grid.IsCircleClear(First.Units[Index].Position, First.Units[Index].Radius));
	}
	TestTrue(TEXT("Same seed, same lineup"), bSame);
	TestTrue(TEXT("Another seed loosens it differently"), bMoved);

	// A column and row must be whole; a spot in a wall is reported.
	FSimContent Bad;
	Errors.Reset();
	FSimContentLoader::LoadFromString(TEXT("scenarios.json"), TEXT(R"json({ "scenarios": [ { "id": "bad", "name": "Bad", "map": [ "..." ],
		"placements": [ { "unit": "orc_brute", "team": "Enemy", "at": [ 1.5, 0 ] } ] } ] })json"), Bad, Errors);
	TestTrue(TEXT("A fractional column is an error"), Errors.Num() > 0);
	Errors.Reset();
	Content.Scenarios.Empty();
	FSimContentLoader::LoadFromString(TEXT("scenarios.json"), TEXT(R"json({ "scenarios": [ { "id": "walled", "name": "Walled", "map": [ ".#." ],
		"placements": [ { "unit": "orc_brute", "team": "Enemy", "pos": [ 2.2, 0.75 ] } ] } ] })json"), Content, Errors);
	TestFalse(TEXT("A spot in a wall fails validation"), FSimContentLoader::Validate(Content, Errors));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
