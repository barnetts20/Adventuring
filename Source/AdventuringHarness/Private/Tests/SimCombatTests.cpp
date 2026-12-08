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
	// Collision combat (Sam, 2026-12-01): a blow that connected lands; its percentile roll only decides the crit.
	const FSimAttackRoll Low = SimCombatMath::ResolveAttackRoll(1, -100, 50, 5);
	TestTrue(TEXT("Even the lowest roll lands: no hit roll any more"), Low.bHit);
	TestFalse(TEXT("...without a crit"), Low.bCrit);
	TestEqual(TEXT("Hit chance is 100%"), Low.HitChance, 100);
	const FSimAttackRoll Crit = SimCombatMath::ResolveAttackRoll(96, 0, 0, 5);
	TestTrue(TEXT("The top 5% crits"), Crit.bHit && Crit.bCrit);
	TestFalse(TEXT("95 doesn't crit at 5%"), SimCombatMath::ResolveAttackRoll(95, 0, 0, 5).bCrit);
	TestTrue(TEXT("A 10% crit chance crits on 91"), SimCombatMath::ResolveAttackRoll(91, 0, 0, 10).bCrit);
	TestFalse(TEXT("Roll 0 (Forewarn's foresight) misses"), SimCombatMath::ResolveAttackRoll(0, 0, 0, 5).bHit);

	// The old hit chance survives as the yardstick for aim: 105 + 5 x (5 - 19) = 35%, clamped to 5..95.
	TestEqual(TEXT("Hit chance from the ratings"), SimCombatMath::HitChancePercent(5, 19), 35);
	TestEqual(TEXT("Tops out at 95%"), SimCombatMath::HitChancePercent(100, 5), 95);
	TestEqual(TEXT("Bottoms out at 5%"), SimCombatMath::HitChancePercent(-100, 50), 5);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCombatDamageTest, "Adventuring.Sim.Combat.Damage", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCombatDamageTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("Armor subtracts"), SimFormulas::MitigatedDamage(10, 3, 0), 7);
	TestEqual(TEXT("Piercing ignores Armor"), SimFormulas::MitigatedDamage(10, 3, 1), 8);
	TestEqual(TEXT("Excess Piercing adds nothing"), SimFormulas::MitigatedDamage(10, 0, 5), 10);
	TestEqual(TEXT("A hit always deals at least 1"), SimFormulas::MitigatedDamage(2, 5, 0), 1);
	TestEqual(TEXT("At least a third of the hit gets through"), SimFormulas::MitigatedDamage(12, 10, 0), 4);
	TestEqual(TEXT("The third rounds down"), SimFormulas::MitigatedDamage(8, 7, 0), 2);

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
	TestFalse(TEXT("Can't walk straight through a wall"),
		SimCombat::ApplyCommand(State, Content, FSimCommand::MakeMove(Guardian, { FIntPoint(0, 0) }), Events, Error));
	TestFalse(TEXT("Can't walk off the map"),
		SimCombat::ApplyCommand(State, Content, FSimCommand::MakeMove(Guardian, { FSimPos(-1.0, 3.75) }), Events, Error));
	TestFalse(TEXT("Enemy can't act on the guardian's turn"),
		SimCombat::ApplyCommand(State, Content, FSimCommand::MakeEndTurn(Brute), Events, Error));
	TestEqual(TEXT("No events from rejected commands"), Events.Num(), 0);

	// Staying in reach: no opportunity attack.
	TestTrue(TEXT("Step within reach"),
		SimCombat::ApplyCommand(State, Content, FSimCommand::MakeMove(Guardian, { FIntPoint(2, 3) }), Events, Error));
	TestEqual(TEXT("No opportunity attack while still adjacent"), CombatTestCountEvents(Events, ESimEventType::OpportunityAttack), 0);
	TestTrue(TEXT("Moved"), State.FindUnit(Guardian)->Position == FIntPoint(2, 3));
	const double SpeedLeft = State.FindUnit(Guardian)->Budget.MoveLeft;
	TestEqual(TEXT("1.5 m spent"), SpeedLeft, State.FindUnit(Guardian)->Stats.Speed - 1.5, 1.e-6);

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
	State.FindUnit(Guardian)->Budget.MoveLeft = 2.0;
	TestFalse(TEXT("Path longer than movement left is rejected"),
		SimCombat::ApplyCommand(State, Content, FSimCommand::MakeMove(Guardian, { FIntPoint(1, 2), FIntPoint(0, 2) }), Events, Error));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCombatMetricMoveTest, "Adventuring.Sim.Combat.MetricMoves", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCombatMetricMoveTest::RunTest(const FString& Parameters)
{
	// Gridless (Sam 2026-12-01): a move costs its length in metres, so a diagonal costs its real length and zig-zagging
	// never beats a straight line.
	FSimState State;
	if (!CombatTestMakeGrid(*this, { TEXT("........"), TEXT("........"), TEXT("........"), TEXT("........"), TEXT("........"), TEXT("........") }, State.Grid))
	{
		return false;
	}
	State.SeedRng(3);
	const int32 Mover = CombatTestPlaceBare(State, TEXT("Mover"), ESimTeam::Party, FIntPoint(0, 0), 10, 0);
	const int32 Foe = CombatTestPlaceBare(State, TEXT("Foe"), ESimTeam::Enemy, FIntPoint(7, 5), 5, 0); // keeps the fight going
	if (Mover == INDEX_NONE || Foe == INDEX_NONE)
	{
		return false;
	}
	State.FindUnit(Mover)->Stats.Speed = 9.0;
	CombatTestGiveTurn(State, Mover);

	const double Diagonal = FMath::Sqrt(2.0) * 1.5;
	FSimPathMap Map;
	SimPathfinding::BuildPathMap(State, *State.FindUnit(Mover), -1, Map);
	TestEqual(TEXT("a straight row of 4 tiles is 6 m"), Map.GetCost(FIntPoint(4, 0)), 6.0, 1.e-6);
	TestEqual(TEXT("one tile diagonally is 2.12 m"), Map.GetCost(FIntPoint(1, 1)), Diagonal, 1.e-6);
	TestEqual(TEXT("two tiles diagonally is 4.24 m"), Map.GetCost(FIntPoint(2, 2)), 2.0 * Diagonal, 1.e-6);
	const double Knight = Map.GetCost(FIntPoint(2, 1));
	const double KnightLine = FMath::Sqrt(3.0 * 3.0 + 1.5 * 1.5);
	TestTrue(FString::Printf(TEXT("a knight's move costs close to its straight line (%.3f vs %.3f)"), Knight, KnightLine),
		Knight >= KnightLine - 1.e-6 && Knight <= KnightLine * 1.03);

	TArray<FSimPos> Path;
	TestTrue(TEXT("a path along the row"), Map.GetPath(FIntPoint(4, 0), Path));
	TestTrue(TEXT("...is one straight segment"), Path.Num() == 1 && Path[0] == FSimPos(FIntPoint(4, 0)));
	TestTrue(TEXT("a path to a knight's-move tile"), Map.GetPath(FIntPoint(4, 2), Path));
	TestTrue(TEXT("...is straightened to one segment"), Path.Num() == 1);

	FString Error;
	const double Zig = SimPathfinding::ValidatePath(State, *State.FindUnit(Mover), { FIntPoint(1, 1), FIntPoint(2, 0) }, -1.0, Error);
	const double Straight = SimPathfinding::ValidatePath(State, *State.FindUnit(Mover), { FIntPoint(1, 0), FIntPoint(2, 0) }, -1.0, Error);
	TestEqual(TEXT("zig-zag out and back costs two diagonals"), Zig, 2.0 * Diagonal, 1.e-6);
	TestEqual(TEXT("straight costs 3 m"), Straight, 3.0, 1.e-6);
	TestTrue(TEXT("any point can be a waypoint"),
		SimPathfinding::ValidatePath(State, *State.FindUnit(Mover), { FSimPos(2.0, 1.3) }, -1.0, Error) > 0.0);

	TArray<FSimEvent> Events;
	TestTrue(TEXT("one diagonal"), SimCombat::ApplyCommand(State, FSimContent(), FSimCommand::MakeMove(Mover, { FIntPoint(1, 1) }), Events, Error));
	TestEqual(TEXT("it cost 2.12 m"), State.FindUnit(Mover)->Budget.MoveLeft, 9.0 - Diagonal, 1.e-6);
	TestTrue(TEXT("facing follows the walk"), State.FindUnit(Mover)->Facing == FSimPos(1.0, 1.0).Normal());
	TestTrue(TEXT("an odd spot"), SimCombat::ApplyCommand(State, FSimContent(), FSimCommand::MakeMove(Mover, { FSimPos(4.1, 2.9) }), Events, Error));
	TestTrue(TEXT("...is where it stands"), State.FindUnit(Mover)->Position == FSimPos(4.1, 2.9));

	// Difficult terrain doubles the metres walked across it.
	FSimState Mud;
	if (!CombatTestMakeGrid(*this, { TEXT(".~~~.") }, Mud.Grid))
	{
		return false;
	}
	Mud.SeedRng(3);
	const int32 Wader = CombatTestPlaceBare(Mud, TEXT("Wader"), ESimTeam::Party, FIntPoint(0, 0), 10, 0);
	const int32 Other = CombatTestPlaceBare(Mud, TEXT("Other"), ESimTeam::Enemy, FIntPoint(4, 0), 5, 0);
	if (Wader == INDEX_NONE || Other == INDEX_NONE)
	{
		return false;
	}
	TestEqual(TEXT("three tiles of mud and one of road: 1.5 x 2 x 2 + 0.75 x 2"),
		SimPathfinding::ValidatePath(Mud, *Mud.FindUnit(Wader), { FSimPos(FIntPoint(3, 0)) }, -1.0, Error), 0.75 + 3.0 + 3.0 + 1.5, 1.e-6);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCombatExtraAttackTest, "Adventuring.Sim.Combat.ExtraAttack", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCombatExtraAttackTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!CombatTestLoadContent(*this, Content))
	{
		return false;
	}
	TestEqual(TEXT("1 swing at L1"), SimFormulas::AttacksPerAction(1), 1);
	TestEqual(TEXT("2 swings at L5"), SimFormulas::AttacksPerAction(5), 2);
	TestEqual(TEXT("3 swings at L11"), SimFormulas::AttacksPerAction(11), 3);
	TestEqual(TEXT("4 swings at L17"), SimFormulas::AttacksPerAction(17), 4);

	for (const int32 Level : { 1, 5, 11 })
	{
		FSimState State;
		if (!CombatTestMakeGrid(*this, { TEXT("......"), TEXT("......") }, State.Grid))
		{
			return false;
		}
		State.SeedRng(17);
		const int32 Guardian = CombatTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(2, 0));
		const int32 Brute = CombatTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(3, 0));
		if (Guardian == INDEX_NONE || Brute == INDEX_NONE)
		{
			return false;
		}
		State.FindUnit(Guardian)->Level = Level;
		State.FindUnit(Brute)->HP = 999; // survives every swing
		CombatTestGiveTurn(State, Guardian);

		TArray<FSimEvent> Events;
		FString Error;
		TestTrue(TEXT("Attack applies"), SimCombat::ApplyCommand(State, Content, FSimCommand::MakeAttack(Guardian, Brute), Events, Error));
		TestEqual(FString::Printf(TEXT("Level %d hero swings"), Level), CombatTestCountEvents(Events, ESimEventType::AttackRolled), SimFormulas::AttacksPerAction(Level));
	}

	// Monsters don't get extra attacks.
	FSimState State;
	CombatTestMakeGrid(*this, { TEXT("......"), TEXT("......") }, State.Grid);
	State.SeedRng(17);
	const int32 Guardian = CombatTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(2, 0));
	const int32 Brute = CombatTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(3, 0));
	if (Guardian == INDEX_NONE || Brute == INDEX_NONE)
	{
		return false;
	}
	State.FindUnit(Brute)->Level = 11;
	State.FindUnit(Guardian)->HP = 999;
	State.FindUnit(Guardian)->Reactions.Reset(); // no Parry or Protective Instinct counter muddying the count
	CombatTestGiveTurn(State, Brute);
	TArray<FSimEvent> Events;
	FString Error;
	SimCombat::ApplyCommand(State, Content, FSimCommand::MakeAttack(Brute, Guardian), Events, Error);
	TestEqual(TEXT("Monster swings once"), CombatTestCountEvents(Events, ESimEventType::AttackRolled), 1);

	// Two-weapon fighting: the Assassin's shortsword and dagger make two swings at level 1, three at 5.
	for (const int32 Level : { 1, 5 })
	{
		FSimState DualState;
		CombatTestMakeGrid(*this, { TEXT("......"), TEXT("......") }, DualState.Grid);
		DualState.SeedRng(17);
		const int32 Assassin = CombatTestPlace(*this, Content, DualState, TEXT("assassin_rogue"), ESimTeam::Party, FIntPoint(2, 0));
		const int32 Target = CombatTestPlace(*this, Content, DualState, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(3, 0));
		if (Assassin == INDEX_NONE || Target == INDEX_NONE)
		{
			return false;
		}
		DualState.FindUnit(Assassin)->Level = Level;
		DualState.FindUnit(Target)->HP = 999;
		CombatTestGiveTurn(DualState, Assassin);
		TArray<FSimEvent> DualEvents;
		TestTrue(TEXT("Dual-wield attack applies"), SimCombat::ApplyCommand(DualState, Content, FSimCommand::MakeAttack(Assassin, Target), DualEvents, Error));
		TestEqual(FString::Printf(TEXT("Level %d Assassin swings with both hands"), Level),
			CombatTestCountEvents(DualEvents, ESimEventType::AttackRolled), SimFormulas::AttacksPerAction(Level) + 1);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCombatOpenerHoldsBackTest, "Adventuring.Sim.Combat.OpenerHoldsBack", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCombatOpenerHoldsBackTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!CombatTestLoadContent(*this, Content))
	{
		return false;
	}

	// Brute far to the right, Guardian a step ahead of the Assassin. Returns how far, in metres along the line, the
	// Assassin ends up short of the brute after the move the AI picks (its current distance if it doesn't move).
	const double BruteX = FSimPos(FIntPoint(11, 1)).X;
	auto DistanceAfterMove = [&](const FIntPoint& GuardianAt) -> double
	{
		FSimState State;
		if (!CombatTestMakeGrid(*this, { TEXT("............"), TEXT("............"), TEXT("............") }, State.Grid))
		{
			return -1.0;
		}
		State.SeedRng(3);
		const int32 Assassin = CombatTestPlace(*this, Content, State, TEXT("assassin_rogue"), ESimTeam::Party, FIntPoint(1, 1));
		const int32 Guardian = CombatTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, GuardianAt);
		const int32 Brute = CombatTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(11, 1));
		if (Assassin == INDEX_NONE || Guardian == INDEX_NONE || Brute == INDEX_NONE)
		{
			return -1.0;
		}
		State.FindUnit(Assassin)->Hand.Reset(); // walking only, no Shadowstep
		CombatTestGiveTurn(State, Assassin);

		FSimBasicAI AI;
		const FSimCommand Command = AI.ChooseCommand(State, Content, Assassin);
		const FSimPos End = (Command.Type == ESimCommandType::Move && Command.Path.Num() > 0) ? Command.Path.Last() : FSimPos(FIntPoint(1, 1));
		return BruteX - End.X;
	};

	// Guardian 12 m from the brute and not engaged: the Assassin stops level with it (within its 1.5 m), not ahead.
	const double HeldBack = DistanceAfterMove(FIntPoint(3, 0));
	TestTrue(FString::Printf(TEXT("Assassin stays level with the front line (%.2f m short)"), HeldBack), HeldBack >= 11.25);

	// Guardian next to the brute: the opening is there, so the Assassin closes in.
	const double Closing = DistanceAfterMove(FIntPoint(10, 1));
	TestTrue(FString::Printf(TEXT("Assassin closes in once an ally is engaged (%.2f m short)"), Closing), Closing >= 0.0 && Closing <= 14.25);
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
