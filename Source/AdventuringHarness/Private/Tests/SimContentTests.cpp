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
	TestEqual(TEXT("Four classes"), Content.Classes.Num(), 4);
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
		TestEqual(TEXT("Guardian HP (doc: 30)"), Guardian.Stats.MaxHP, 30);
		TestEqual(TEXT("Guardian accuracy (doc: +5)"), Guardian.Stats.Accuracy, 5);
		TestEqual(TEXT("Guardian Armor: chain mail 4 + shield 1"), Guardian.Stats.Armor, 5);
		TestEqual(TEXT("Guardian Evasion (doc: 10)"), Guardian.Stats.Evasion, 10);
		TestEqual(TEXT("Guardian speed: 6 + 1 - 1"), Guardian.Stats.Speed, 6);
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
		TestEqual(TEXT("Assassin crit range"), Assassin.Stats.CritRangeMin, 19);
		TestEqual(TEXT("Assassin speed: small 5 + 1"), Assassin.Stats.Speed, 6);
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
		TestEqual(TEXT("Guardian L10 HP (doc: 111)"), GuardianL10.Stats.MaxHP, 111);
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

	TestEqual(TEXT("12 wide"), State.Grid.Width, 12);
	TestEqual(TEXT("12 tall"), State.Grid.Height, 12);
	TestEqual(TEXT("10 units"), State.Units.Num(), 10);
	TestEqual(TEXT("4 party members"), State.CountLiving(ESimTeam::Party), 4);
	TestEqual(TEXT("6 enemies"), State.CountLiving(ESimTeam::Enemy), 6);

	// Ids are unique and lookups work.
	TSet<int32> Ids;
	for (const FSimUnit& Unit : State.Units)
	{
		TestFalse(*FString::Printf(TEXT("Id %d is unique"), Unit.Id), Ids.Contains(Unit.Id));
		Ids.Add(Unit.Id);
		TestTrue(TEXT("FindUnitAt finds the unit on its tile"), State.FindUnitAt(Unit.Position) == State.FindUnit(Unit.Id));
	}

	// Copies are independent (needed for AI lookahead).
	FSimState Copy = State;
	Copy.Units[0].HP = 0;
	TestTrue(TEXT("Copy doesn't alias the original"), State.Units[0].IsAlive());

	// Same seed, same RNG stream.
	FSimState Again;
	Errors.Reset();
	FSimScenarioBuilder::Build(Content, TEXT("bandit_ambush_l1"), 42, Again, Errors);
	TestEqual(TEXT("Same seed -> same first roll"), Again.CombatRng.RollDie(20), State.CombatRng.RollDie(20));

	// Placing a unit on an occupied tile fails.
	FString PlaceError;
	TestEqual(TEXT("Occupied tile is refused"), State.AddUnit(State.Units[0], PlaceError), static_cast<int32>(INDEX_NONE));

	AddInfo(TEXT("\n") + SimDebugText::DrawGrid(State));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
