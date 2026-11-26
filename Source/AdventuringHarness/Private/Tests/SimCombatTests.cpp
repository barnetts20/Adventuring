// Adventuring - automation tests for combat math, movement, the turn loop and the fight runner.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimCombat.h"
#include "SimCombatMath.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimController.h"
#include "SimDebugText.h"
#include "SimFightRunner.h"
#include "SimFormulas.h"
#include "SimGrid.h"
#include "SimPathfinding.h"
#include "SimState.h"
#include "SimUnit.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	bool CombatTestLoadContent(FAutomationTestBase& Test, FSimContent& OutContent)
	{
		TArray<FString> Errors;
		const bool bLoaded = FSimContentLoader::LoadFromDirectory(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")), OutContent, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return bLoaded;
	}

	bool CombatTestMakeGrid(FAutomationTestBase& Test, const TArray<FString>& Rows, FSimGrid& OutGrid)
	{
		FString Error;
		if (!FSimGrid::FromAscii(Rows, OutGrid, Error))
		{
			Test.AddError(Error);
			return false;
		}
		return true;
	}

	/** Builds a unit from a SimData template and places it. Returns its id or INDEX_NONE. */
	int32 CombatTestPlace(FAutomationTestBase& Test, const FSimContent& Content, FSimState& State, const TCHAR* TemplateId,
		ESimTeam Team, const FIntPoint& At)
	{
		const FSimUnitTemplate* Template = Content.FindUnit(FName(TemplateId));
		if (!Template)
		{
			Test.AddError(FString::Printf(TEXT("Missing unit template '%s'"), TemplateId));
			return INDEX_NONE;
		}
		FSimUnit Unit;
		TArray<FString> Errors;
		if (!FSimUnitFactory::Build(Content, *Template, 0, Unit, Errors))
		{
			for (const FString& Error : Errors)
			{
				Test.AddError(Error);
			}
			return INDEX_NONE;
		}
		Unit.Team = Team;
		Unit.Position = At;
		FString PlaceError;
		const int32 Id = State.AddUnit(Unit, PlaceError);
		if (Id == INDEX_NONE)
		{
			Test.AddError(PlaceError);
		}
		return Id;
	}

	/** A bare unit for turn-order tests. */
	int32 CombatTestPlaceBare(FSimState& State, const TCHAR* Name, ESimTeam Team, const FIntPoint& At, int32 Initiative, int32 Agility)
	{
		FSimUnit Unit;
		Unit.Name = Name;
		Unit.Team = Team;
		Unit.Position = At;
		Unit.HP = 10;
		Unit.Initiative = Initiative;
		Unit.Attributes.Set(ESimAttribute::Agility, Agility);
		FString Error;
		return State.AddUnit(Unit, Error);
	}

	/** Puts the state mid-combat with exactly one unit's turn open, skipping the initiative roll. */
	void CombatTestGiveTurn(FSimState& State, int32 UnitId)
	{
		State.bCombatStarted = true;
		State.bCombatOver = false;
		State.Round = 1;
		State.InitiativeOrder.Reset();
		State.InitiativeOrder.Add(UnitId);
		for (const FSimUnit& Unit : State.Units)
		{
			if (Unit.Id != UnitId)
			{
				State.InitiativeOrder.Add(Unit.Id);
			}
		}
		State.GroupStart = 0;
		State.GroupEnd = 1;
		for (FSimUnit& Unit : State.Units)
		{
			Unit.Budget = FSimTurnBudget();
			Unit.Budget.MoveLeft = Unit.Stats.Speed;
		}
	}

	int32 CombatTestCountEvents(const TArray<FSimEvent>& Events, ESimEventType Type)
	{
		int32 Count = 0;
		for (const FSimEvent& Event : Events)
		{
			Count += Event.Type == Type ? 1 : 0;
		}
		return Count;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCombatAttackRollTest, "Adventuring.Sim.Combat.AttackRoll", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCombatAttackRollTest::RunTest(const FString& Parameters)
{
	const FSimAttackRoll AutoMiss = SimCombatMath::ResolveAttackRoll(1, 100, 5, 20);
	TestFalse(TEXT("Natural 1 misses even with huge accuracy"), AutoMiss.bHit);

	const FSimAttackRoll AutoHit = SimCombatMath::ResolveAttackRoll(20, -100, 50, 20);
	TestTrue(TEXT("Natural 20 hits even against huge Evasion"), AutoHit.bHit);
	TestTrue(TEXT("Natural 20 crits"), AutoHit.bCrit);

	const FSimAttackRoll Meets = SimCombatMath::ResolveAttackRoll(14, 5, 19, 20);
	TestEqual(TEXT("Total is natural + accuracy"), Meets.Total, 19);
	TestTrue(TEXT("Meeting Evasion hits"), Meets.bHit);
	TestFalse(TEXT("A normal hit isn't a crit"), Meets.bCrit);

	TestFalse(TEXT("One under Evasion misses"), SimCombatMath::ResolveAttackRoll(13, 5, 19, 20).bHit);

	const FSimAttackRoll WideCrit = SimCombatMath::ResolveAttackRoll(19, 0, 50, 19);
	TestTrue(TEXT("Crit range 19+ crits on 19"), WideCrit.bHit && WideCrit.bCrit);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCombatDamageTest, "Adventuring.Sim.Combat.Damage", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCombatDamageTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("Armor subtracts"), SimFormulas::MitigatedDamage(10, 3, 0), 7);
	TestEqual(TEXT("Piercing ignores Armor"), SimFormulas::MitigatedDamage(10, 3, 1), 8);
	TestEqual(TEXT("Excess Piercing adds nothing"), SimFormulas::MitigatedDamage(10, 0, 5), 10);
	TestEqual(TEXT("A hit always deals at least 1"), SimFormulas::MitigatedDamage(2, 5, 0), 1);

	FSimUnit Unit;
	Unit.HP = 10;
	Unit.Guard = 3;
	const FSimDamageResult Soaked = SimCombatMath::ApplyDamage(Unit, 5);
	TestEqual(TEXT("Guard absorbs first"), Soaked.AbsorbedByGuard, 3);
	TestEqual(TEXT("Rest goes to HP"), Soaked.HPLost, 2);
	TestEqual(TEXT("HP after"), Unit.HP, 8);
	TestEqual(TEXT("Guard spent"), Unit.Guard, 0);
	TestFalse(TEXT("Not downed"), Soaked.bDowned);

	const FSimDamageResult Lethal = SimCombatMath::ApplyDamage(Unit, 20);
	TestTrue(TEXT("Downed"), Lethal.bDowned);
	TestEqual(TEXT("HP lost is capped at HP left"), Lethal.HPLost, 8);
	TestFalse(TEXT("Dead"), Unit.IsAlive());

	TestEqual(TEXT("Brace Guard at proficiency 2"), SimFormulas::BraceGuard(2), 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCombatSightTest, "Adventuring.Sim.Combat.SightAndCover", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCombatSightTest::RunTest(const FString& Parameters)
{
	FSimGrid Grid;
	if (!CombatTestMakeGrid(*this, { TEXT("......."), TEXT("..#...."), TEXT("..c..c."), TEXT(".......") }, Grid))
	{
		return false;
	}

	TestTrue(TEXT("Clear row has sight"), SimCombatMath::HasLineOfSight(Grid, FIntPoint(0, 0), FIntPoint(6, 0)));
	TestFalse(TEXT("Wall blocks sight"), SimCombatMath::HasLineOfSight(Grid, FIntPoint(0, 1), FIntPoint(6, 1)));
	TestTrue(TEXT("Low wall doesn't block sight"), SimCombatMath::HasLineOfSight(Grid, FIntPoint(0, 2), FIntPoint(6, 2)));

	TestTrue(TEXT("Low wall next to the target gives cover"), SimCombatMath::HasCover(Grid, FIntPoint(0, 2), FIntPoint(6, 2)));
	TestFalse(TEXT("Low wall far from the target gives none"), SimCombatMath::HasCover(Grid, FIntPoint(0, 2), FIntPoint(4, 2)));
	TestFalse(TEXT("Open line gives none"), SimCombatMath::HasCover(Grid, FIntPoint(0, 3), FIntPoint(6, 3)));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCombatInitiativeTest, "Adventuring.Sim.Combat.InitiativeGroups", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCombatInitiativeTest::RunTest(const FString& Parameters)
{
	FSimState State;
	if (!CombatTestMakeGrid(*this, { TEXT("......") }, State.Grid))
	{
		return false;
	}

	const int32 P1 = CombatTestPlaceBare(State, TEXT("P1"), ESimTeam::Party, FIntPoint(0, 0), 15, 10);
	const int32 P2 = CombatTestPlaceBare(State, TEXT("P2"), ESimTeam::Party, FIntPoint(1, 0), 18, 10);
	const int32 E1 = CombatTestPlaceBare(State, TEXT("E1"), ESimTeam::Enemy, FIntPoint(2, 0), 12, 10);
	const int32 E2 = CombatTestPlaceBare(State, TEXT("E2"), ESimTeam::Enemy, FIntPoint(3, 0), 12, 14);
	const int32 E3 = CombatTestPlaceBare(State, TEXT("E3"), ESimTeam::Enemy, FIntPoint(4, 0), 11, 10);
	const int32 P3 = CombatTestPlaceBare(State, TEXT("P3"), ESimTeam::Party, FIntPoint(5, 0), 10, 10);

	SimCombat::SortInitiativeOrder(State);
	const TArray<int32> Expected = { P2, P1, E2, E1, E3, P3 };
	if (!TestTrue(TEXT("Order: highest first, ties to higher Agility"), State.InitiativeOrder == Expected))
	{
		FString Got;
		for (const int32 Id : State.InitiativeOrder)
		{
			Got += FString::Printf(TEXT(" %s"), *State.FindUnit(Id)->Name);
		}
		AddInfo(FString::Printf(TEXT("Got order:%s"), *Got));
	}

	TestEqual(TEXT("Adjacent party members share a group"), SimCombat::FindGroupEnd(State, 0), 2);
	TestEqual(TEXT("Enemies act alone"), SimCombat::FindGroupEnd(State, 2), 3);
	TestEqual(TEXT("Last party member alone"), SimCombat::FindGroupEnd(State, 5), 6);

	// With every enemy between them down, P1/P2 and P3 merge into one group.
	State.FindUnit(E1)->HP = 0;
	State.FindUnit(E2)->HP = 0;
	State.FindUnit(E3)->HP = 0;
	TestEqual(TEXT("Downed enemies don't split the party"), SimCombat::FindGroupEnd(State, 0), 6);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCombatMovementTest, "Adventuring.Sim.Combat.Movement", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCombatMovementTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!CombatTestLoadContent(*this, Content))
	{
		return false;
	}

	FSimState State;
	if (!CombatTestMakeGrid(*this, { TEXT("......"), TEXT(".#...."), TEXT("......"), TEXT("......") }, State.Grid))
	{
		return false;
	}
	State.SeedRng(7);

	const int32 Guardian = CombatTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(2, 2));
	const int32 Brute = CombatTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(3, 2));
	if (Guardian == INDEX_NONE || Brute == INDEX_NONE)
	{
		return false;
	}
	CombatTestGiveTurn(State, Guardian);

	TArray<FSimEvent> Events;
	FString Error;

	// Illegal moves leave the state alone.
	TestFalse(TEXT("Can't move onto an enemy"),
		SimCombat::ApplyCommand(State, Content, FSimCommand::MakeMove(Guardian, { FIntPoint(3, 2) }), Events, Error));
	TestFalse(TEXT("Can't move into a wall"),
		SimCombat::ApplyCommand(State, Content, FSimCommand::MakeMove(Guardian, { FIntPoint(1, 1) }), Events, Error));
	TestFalse(TEXT("Can't teleport"),
		SimCombat::ApplyCommand(State, Content, FSimCommand::MakeMove(Guardian, { FIntPoint(5, 0) }), Events, Error));
	TestFalse(TEXT("Enemy can't act on the guardian's turn"),
		SimCombat::ApplyCommand(State, Content, FSimCommand::MakeEndTurn(Brute), Events, Error));
	TestEqual(TEXT("No events from rejected commands"), Events.Num(), 0);

	// Staying in reach: no opportunity attack.
	TestTrue(TEXT("Step within reach"),
		SimCombat::ApplyCommand(State, Content, FSimCommand::MakeMove(Guardian, { FIntPoint(2, 3) }), Events, Error));
	TestEqual(TEXT("No opportunity attack while still adjacent"), CombatTestCountEvents(Events, ESimEventType::OpportunityAttack), 0);
	TestTrue(TEXT("Moved"), State.FindUnit(Guardian)->Position == FIntPoint(2, 3));
	const int32 SpeedLeft = State.FindUnit(Guardian)->Budget.MoveLeft;
	TestEqual(TEXT("One tile spent"), SpeedLeft, State.FindUnit(Guardian)->Stats.Speed - 1);

	// Leaving reach provokes, once per round.
	Events.Reset();
	TestTrue(TEXT("Step away"),
		SimCombat::ApplyCommand(State, Content, FSimCommand::MakeMove(Guardian, { FIntPoint(1, 3) }), Events, Error));
	TestEqual(TEXT("Leaving reach provokes"), CombatTestCountEvents(Events, ESimEventType::OpportunityAttack), 1);
	TestEqual(TEXT("The attack is rolled"), CombatTestCountEvents(Events, ESimEventType::AttackRolled), 1);
	TestTrue(TEXT("Brute spent its reaction"), State.FindUnit(Brute)->Budget.bReactionUsed);

	// Moving back in and out again: the brute has no reaction left.
	Events.Reset();
	TestTrue(TEXT("Step back in and out"),
		SimCombat::ApplyCommand(State, Content, FSimCommand::MakeMove(Guardian, { FIntPoint(2, 3), FIntPoint(1, 3) }), Events, Error));
	TestEqual(TEXT("No reaction, no second attack"), CombatTestCountEvents(Events, ESimEventType::OpportunityAttack), 0);

	// Over budget.
	State.FindUnit(Guardian)->Budget.MoveLeft = 1;
	TestFalse(TEXT("Path longer than movement left is rejected"),
		SimCombat::ApplyCommand(State, Content, FSimCommand::MakeMove(Guardian, { FIntPoint(1, 2), FIntPoint(0, 2) }), Events, Error));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCombatTurnFlowTest, "Adventuring.Sim.Combat.TurnFlow", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCombatTurnFlowTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!CombatTestLoadContent(*this, Content))
	{
		return false;
	}

	FSimState State;
	if (!CombatTestMakeGrid(*this, { TEXT("......"), TEXT("......") }, State.Grid))
	{
		return false;
	}
	State.SeedRng(11);
	const int32 Guardian = CombatTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(2, 0));
	const int32 Brute = CombatTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(3, 0));
	if (Guardian == INDEX_NONE || Brute == INDEX_NONE)
	{
		return false;
	}

	TArray<FSimEvent> Events;
	SimCombat::StartCombat(State, Content, Events);
	TestEqual(TEXT("Round 1"), State.Round, 1);
	TestEqual(TEXT("Both rolled initiative"), CombatTestCountEvents(Events, ESimEventType::InitiativeRolled), 2);

	TArray<int32> Active;
	SimCombat::GetActiveUnits(State, Active);
	if (!TestEqual(TEXT("One unit acts first"), Active.Num(), 1))
	{
		return false;
	}
	const int32 First = Active[0];
	const int32 Second = First == Guardian ? Brute : Guardian;

	FString Error;
	TestTrue(TEXT("Attack"), SimCombat::ApplyCommand(State, Content, FSimCommand::MakeAttack(First, Second), Events, Error));
	TestFalse(TEXT("Only one primary per turn"), SimCombat::ApplyCommand(State, Content, FSimCommand::MakeAttack(First, Second), Events, Error));
	TestTrue(TEXT("Brace"), SimCombat::ApplyCommand(State, Content, FSimCommand::MakeBrace(First), Events, Error));
	TestTrue(TEXT("Guard gained"), State.FindUnit(First)->Guard > 0);
	TestFalse(TEXT("Only one quick per turn"), SimCombat::ApplyCommand(State, Content, FSimCommand::MakeBrace(First), Events, Error));
	TestTrue(TEXT("End turn"), SimCombat::ApplyCommand(State, Content, FSimCommand::MakeEndTurn(First), Events, Error));

	if (SimCombat::IsOver(State))
	{
		return true; // a crit can't one-shot either side at level 1, but don't fail on content changes
	}

	SimCombat::GetActiveUnits(State, Active);
	TestEqual(TEXT("Turn passes to the other unit"), Active.Num() == 1 ? Active[0] : INDEX_NONE, Second);
	TestTrue(TEXT("Second ends turn"), SimCombat::ApplyCommand(State, Content, FSimCommand::MakeEndTurn(Second), Events, Error));

	TestEqual(TEXT("Round 2 begins"), State.Round, 2);
	TestEqual(TEXT("Guard drops at the start of your next turn"), State.FindUnit(First)->Guard, 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCombatDuelDeterminismTest, "Adventuring.Sim.Combat.DuelDeterminism", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCombatDuelDeterminismTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!CombatTestLoadContent(*this, Content))
	{
		return false;
	}

	FSimBasicAI AI;
	FSimFightRunner::FOptions Options;
	Options.bKeepEvents = true;

	FSimFightResult Results[2];
	for (FSimFightResult& Result : Results)
	{
		FSimState State;
		TArray<FString> Errors;
		if (!FSimScenarioBuilder::Build(Content, FName(TEXT("duel_guardian_vs_brute")), 1234, State, Errors))
		{
			for (const FString& Error : Errors)
			{
				AddError(Error);
			}
			return false;
		}
		Result = FSimFightRunner::Run(State, Content, AI, AI, Options);
	}

	TestFalse(TEXT("Duel finishes"), Results[0].bTimedOut);
	TestTrue(TEXT("Someone wins"), Results[0].Winner != ESimTeam::Neutral);
	TestEqual(TEXT("AI never issues illegal commands"), Results[0].RejectedCommands, 0);
	if (Results[0].RejectedCommands > 0)
	{
		AddInfo(Results[0].FirstRejection);
	}
	TestTrue(TEXT("Attacks happened"), Results[0].Attacks > 0);

	TestEqual(TEXT("Same winner"), static_cast<int32>(Results[0].Winner), static_cast<int32>(Results[1].Winner));
	TestEqual(TEXT("Same length"), Results[0].Rounds, Results[1].Rounds);
	TestEqual(TEXT("Same HP left"), Results[0].PartyHPEnd, Results[1].PartyHPEnd);
	TestEqual(TEXT("Same event count"), Results[0].Events.Num(), Results[1].Events.Num());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCombatAmbushBatchTest, "Adventuring.Sim.Combat.AmbushBatch", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCombatAmbushBatchTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!CombatTestLoadContent(*this, Content))
	{
		return false;
	}

	FSimBasicAI AI;
	FSimFightRunner::FOptions Options;
	Options.MaxRounds = 30;

	int32 PartyWins = 0;
	int32 TotalRounds = 0;
	int32 PartyCards = 0;
	int32 EnemyCards = 0;
	int32 Reactions = 0;
	int32 PartyPrompts = 0;
	constexpr int32 Fights = 50;
	for (int32 Seed = 1; Seed <= Fights; ++Seed)
	{
		FSimState State;
		TArray<FString> Errors;
		if (!FSimScenarioBuilder::Build(Content, FName(TEXT("bandit_ambush_l1")), static_cast<uint64>(Seed), State, Errors))
		{
			for (const FString& Error : Errors)
			{
				AddError(Error);
			}
			return false;
		}

		const FSimFightResult Result = FSimFightRunner::Run(State, Content, AI, AI, Options);
		if (Result.bTimedOut)
		{
			AddError(FString::Printf(TEXT("Seed %d timed out after %d rounds:\n%s"), Seed, Result.Rounds, *SimDebugText::DrawGrid(State)));
		}
		if (Result.RejectedCommands > 0)
		{
			AddError(FString::Printf(TEXT("Seed %d: %d rejected AI commands, first: %s"), Seed, Result.RejectedCommands, *Result.FirstRejection));
		}
		PartyWins += Result.Winner == ESimTeam::Party ? 1 : 0;
		TotalRounds += Result.Rounds;
		PartyCards += Result.PartyCardsPlayed;
		EnemyCards += Result.EnemyCardsPlayed;
		Reactions += Result.ReactionsUsed;
		PartyPrompts += Result.PartyReactionPrompts;
	}

	TestTrue(TEXT("The party AI plays cards"), PartyCards > 0);
	TestTrue(TEXT("The enemy AI plays cards"), EnemyCards > 0);
	TestTrue(TEXT("Reactions get used"), Reactions > 0);
	AddInfo(FString::Printf(TEXT("Ambush: party won %d of %d, average %.1f rounds, %.1f party and %.1f enemy cards a fight"),
		PartyWins, Fights, static_cast<double>(TotalRounds) / Fights, static_cast<double>(PartyCards) / Fights, static_cast<double>(EnemyCards) / Fights));
	AddInfo(FString::Printf(TEXT("Ambush: %.1f reactions a fight, %.2f party reaction prompts a round"),
		static_cast<double>(Reactions) / Fights, TotalRounds > 0 ? static_cast<double>(PartyPrompts) / TotalRounds : 0.0));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
