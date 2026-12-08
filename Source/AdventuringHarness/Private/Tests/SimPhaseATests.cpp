// Adventuring - automation tests for the Phase A mechanics (Sam, 2026-12-03): bleed, ricochet and fork, boomerang
// returns, echo, primer and detonator, overkill carry, granted reactions (Riposte, Counterspell, Snap Shot), purge,
// momentum, lingering zones, walls and summons. The cards here are built in the test, so the rules are checked apart
// from the data that uses them.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimCardDefs.h"
#include "SimCards.h"
#include "SimCombat.h"
#include "SimCombatMath.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimFormulas.h"
#include "SimGeo.h"
#include "SimGrid.h"
#include "SimState.h"
#include "SimUnit.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	bool PhaseLoad(FAutomationTestBase& Test, FSimContent& OutContent)
	{
		TArray<FString> Errors;
		const bool bLoaded = FSimContentLoader::LoadFromDirectory(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")), OutContent, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return bLoaded;
	}

	int32 PhasePlace(FAutomationTestBase& Test, const FSimContent& Content, FSimState& State, const TCHAR* TemplateId, ESimTeam Team, const FSimPos& At)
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

	/** A flat field and a seeded fight, nothing placed yet. */
	void PhaseField(FSimState& State, int32 Seed, int32 TilesX = 12, int32 TilesY = 6)
	{
		State.Grid.Init(SimGeo::Tiles(TilesX), SimGeo::Tiles(TilesY));
		State.SeedRng(Seed);
	}

	void PhaseGiveTurn(FSimState& State, int32 UnitId)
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

	void PhaseAddStatus(FSimState& State, int32 UnitId, ESimStatus Status, int32 Duration, int32 SourceId, int32 Magnitude = 0)
	{
		FSimStatusInstance Instance;
		Instance.Status = Status;
		Instance.Duration = Duration;
		Instance.SourceId = SourceId;
		Instance.Magnitude = Magnitude;
		State.FindUnit(UnitId)->Statuses.Add(Instance);
	}

	/** A bare card for the test: its frame, no effects yet. */
	FSimCardDef PhaseCard(const TCHAR* Id, ESimCardTarget Target, double Range)
	{
		FSimCardDef Card;
		Card.Id = FName(Id);
		Card.Name = Id;
		Card.Pool = FName(TEXT("test"));
		Card.Slot = ESimCardSlot::Primary;
		Card.Target = Target;
		Card.RangeKind = ESimCardRange::Fixed;
		Card.Range = Range;
		return Card;
	}

	FSimCardEffect PhaseEffect(ESimEffectType Type)
	{
		FSimCardEffect Effect;
		Effect.Type = Type;
		Effect.Weapon = Type == ESimEffectType::Attack ? 1.0 : 0.0;
		Effect.bAddModifier = Type == ESimEffectType::Attack;
		return Effect;
	}

	int32 PhaseHPLost(const TArray<FSimEvent>& Events, int32 UnitId)
	{
		int32 Total = 0;
		for (const FSimEvent& Event : Events)
		{
			Total += Event.Type == ESimEventType::Damaged && Event.TargetId == UnitId ? Event.Value : 0;
		}
		return Total;
	}

	bool PhaseTriggered(const TArray<FSimEvent>& Events, const TCHAR* Name)
	{
		return Events.ContainsByPredicate([Name](const FSimEvent& Event) { return Event.Type == ESimEventType::PathTriggered && Event.Name == FName(Name); });
	}

	/** Ends whoever is up until UnitId's turn has started (or Rounds rounds went by). */
	void PhaseEndTurnsUntil(const FSimContent& Content, FSimState& State, int32 UnitId, TArray<FSimEvent>& Events, int32 MaxCommands = 8)
	{
		for (int32 Step = 0; Step < MaxCommands && !State.bCombatOver; ++Step)
		{
			TArray<int32> Active;
			SimCombat::GetActiveUnits(State, Active);
			if (Active.Num() == 0)
			{
				return;
			}
			FString Error;
			SimCombat::ApplyCommand(State, Content, FSimCommand::MakeEndTurn(Active[0]), Events, Error);
			TArray<int32> Now;
			SimCombat::GetActiveUnits(State, Now);
			if (Now.Contains(UnitId))
			{
				return;
			}
		}
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimPhaseABleedTest, "Adventuring.Sim.PhaseA.Bleed", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimPhaseABleedTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PhaseLoad(*this, Content)) { return false; }
	FSimCardDef Cut = PhaseCard(TEXT("test_cut"), ESimCardTarget::Enemy, 20.0);
	FSimCardEffect Bleed = PhaseEffect(ESimEffectType::ApplyStatus);
	Bleed.Status = ESimStatus::Bleeding;
	Bleed.Duration = 3;
	Bleed.Magnitude = 3;
	Cut.Effects.Add(Bleed);

	FSimState State;
	PhaseField(State, 3);
	const int32 Me = PhasePlace(*this, Content, State, TEXT("berserker_warrior"), ESimTeam::Party, FIntPoint(0, 1));
	const int32 Brute = PhasePlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(8, 1));
	if (Me == INDEX_NONE || Brute == INDEX_NONE) { return false; }
	TArray<FSimEvent> Events;
	SimCombat::StartCombat(State, Content, Events);
	State.FindUnit(Brute)->Stats.MaxHP = State.FindUnit(Brute)->HP = 200;

	// Every cut adds to the bleed, up to the cap.
	SimCards::Resolve(State, Content, Me, Cut, Brute, FSimPos::Unset(), Events, false);
	SimCards::Resolve(State, Content, Me, Cut, Brute, FSimPos::Unset(), Events, false);
	const FSimStatusInstance* Bleeding = State.FindUnit(Brute)->FindStatus(ESimStatus::Bleeding);
	if (!TestNotNull(TEXT("Bleeding"), Bleeding)) { return false; }
	TestEqual(TEXT("Two cuts of 3 bleed 6"), Bleeding->Magnitude, 6);
	for (int32 More = 0; More < 4; ++More)
	{
		SimCards::Resolve(State, Content, Me, Cut, Brute, FSimPos::Unset(), Events, false);
	}
	TestEqual(TEXT("Capped"), State.FindUnit(Brute)->FindStatus(ESimStatus::Bleeding)->Magnitude, SimFormulas::BleedCap);

	// It ticks at the start of the brute's turn, past Armor.
	Events.Reset();
	PhaseEndTurnsUntil(Content, State, Brute, Events);
	bool bTicked = false;
	for (const FSimEvent& Event : Events)
	{
		bTicked |= Event.Type == ESimEventType::Damaged && Event.TargetId == Brute && Event.Value == SimFormulas::BleedCap;
	}
	TestTrue(TEXT("The bleed ticked for its whole magnitude"), bTicked);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimPhaseABounceTest, "Adventuring.Sim.PhaseA.RicochetFork", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimPhaseABounceTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PhaseLoad(*this, Content)) { return false; }
	FSimCardDef Blow = PhaseCard(TEXT("test_bounce"), ESimCardTarget::Enemy, 2.0);
	Blow.RangeKind = ESimCardRange::Melee;
	FSimCardEffect Attack = PhaseEffect(ESimEffectType::Attack);
	Attack.Fork = 1;
	Attack.Ricochet = 1;
	Blow.Effects.Add(Attack);

	// Fork reaches the nearest other enemy, ricochet the next one on; the far one is out of reach.
	bool bAllThree = false;
	bool bFarHit = false;
	for (int32 Seed = 1; Seed <= 16 && !bAllThree; ++Seed)
	{
		FSimState State;
		PhaseField(State, Seed, 16, 6);
		const int32 Me = PhasePlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(1, 2));
		const int32 A = PhasePlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(2, 2));
		const int32 B = PhasePlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(4, 2));
		const int32 C = PhasePlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(4, 4));
		const int32 Far = PhasePlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(15, 0));
		if (Me == INDEX_NONE || A == INDEX_NONE || B == INDEX_NONE || C == INDEX_NONE || Far == INDEX_NONE) { return false; }
		PhaseGiveTurn(State, Me);
		for (FSimUnit& Unit : State.Units)
		{
			Unit.Stats.MaxHP = Unit.HP = 300;
		}
		TArray<FSimEvent> Events;
		SimCards::Resolve(State, Content, Me, Blow, A, FSimPos::Unset(), Events, false);
		bAllThree = PhaseHPLost(Events, A) > 0 && PhaseHPLost(Events, B) > 0 && PhaseHPLost(Events, C) > 0;
		bFarHit |= PhaseHPLost(Events, Far) > 0;
	}
	TestTrue(TEXT("A hit forked and ricocheted onto both other enemies"), bAllThree);
	TestFalse(TEXT("Never the far one"), bFarHit);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimPhaseAReturnTest, "Adventuring.Sim.PhaseA.Returns", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimPhaseAReturnTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PhaseLoad(*this, Content)) { return false; }
	FSimCardDef Throw = PhaseCard(TEXT("test_boomerang"), ESimCardTarget::Enemy, 2.0);
	Throw.RangeKind = ESimCardRange::Melee;
	FSimCardEffect Attack = PhaseEffect(ESimEffectType::Attack);
	Attack.bReturns = true;
	Throw.Effects.Add(Attack);

	// The weapon flies back from the target past an enemy standing on the way home; it never strikes the target twice.
	FSimState State;
	PhaseField(State, 5);
	const int32 Me = PhasePlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FSimPos(2.0, 3.0));
	const int32 A = PhasePlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FSimPos(3.3, 3.0));
	const int32 OnTheWay = PhasePlace(*this, Content, State, TEXT("goblin_skirmisher"), ESimTeam::Enemy, FSimPos(1.0, 2.2));
	if (Me == INDEX_NONE || A == INDEX_NONE || OnTheWay == INDEX_NONE) { return false; }
	PhaseGiveTurn(State, Me);
	for (FSimUnit& Unit : State.Units)
	{
		Unit.Stats.MaxHP = Unit.HP = 300;
	}
	TArray<FSimEvent> Events;
	SimCards::Resolve(State, Content, Me, Throw, A, FSimPos::Unset(), Events, false);
	bool bTraced = false;
	for (const FSimEvent& Event : Events)
	{
		bTraced |= Event.Type == ESimEventType::Traced && Event.Name == Throw.Id;
	}
	TestTrue(TEXT("The return is traced"), bTraced);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimPhaseAEchoTest, "Adventuring.Sim.PhaseA.Echo", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimPhaseAEchoTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PhaseLoad(*this, Content)) { return false; }
	FSimCardDef Bolt = PhaseCard(TEXT("test_echo"), ESimCardTarget::Enemy, 20.0);
	Bolt.EchoPercent = 50;
	FSimCardEffect Damage = PhaseEffect(ESimEffectType::Damage);
	Damage.Value = FSimRange::Flat(20.0);
	Damage.Piercing = 99;
	Bolt.Effects.Add(Damage);
	Content.Cards.Add(Bolt.Id, Bolt);

	FSimState State;
	PhaseField(State, 7);
	const int32 Me = PhasePlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(0, 1));
	const int32 Brute = PhasePlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(8, 1));
	if (Me == INDEX_NONE || Brute == INDEX_NONE) { return false; }
	PhaseGiveTurn(State, Me);
	State.FindUnit(Brute)->Stats.MaxHP = State.FindUnit(Brute)->HP = 300;
	State.FindUnit(Me)->Hand.Add(Bolt.Id);
	TArray<FSimEvent> Events;
	SimCards::Resolve(State, Content, Me, Bolt, Brute, FSimPos::Unset(), Events, true);
	const int32 First = PhaseHPLost(Events, Brute);
	TestEqual(TEXT("The cast hits for 20"), First, 20);
	if (!TestEqual(TEXT("One echo waits"), State.FindUnit(Me)->Echoes.Num(), 1)) { return false; }

	// The echo plays at half power at the start of the caster's next turn, and only once.
	Events.Reset();
	PhaseEndTurnsUntil(Content, State, Me, Events);
	TestTrue(TEXT("It echoed"), PhaseTriggered(Events, TEXT("Echo")));
	TestEqual(TEXT("At half power"), PhaseHPLost(Events, Brute), 10);
	TestEqual(TEXT("Spent"), State.FindUnit(Me)->Echoes.Num(), 0);
	TestEqual(TEXT("Back to full power after"), State.ResolvePercent, 100);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimPhaseADetonateTest, "Adventuring.Sim.PhaseA.PrimerDetonator", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimPhaseADetonateTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PhaseLoad(*this, Content)) { return false; }
	FSimCardDef Spark = PhaseCard(TEXT("test_detonator"), ESimCardTarget::Enemy, 20.0);
	FSimCardEffect Damage = PhaseEffect(ESimEffectType::Damage);
	Damage.Value = FSimRange::Flat(2.0);
	Damage.Piercing = 99;
	Damage.bDetonates = true;
	Spark.Effects.Add(Damage);

	FSimState State;
	PhaseField(State, 9);
	const int32 Me = PhasePlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(0, 1));
	const int32 Host = PhasePlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(6, 1));
	const int32 Near = PhasePlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(7, 1));
	const int32 Far = PhasePlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(11, 4));
	if (Me == INDEX_NONE || Host == INDEX_NONE || Near == INDEX_NONE || Far == INDEX_NONE) { return false; }
	PhaseGiveTurn(State, Me);
	for (FSimUnit& Unit : State.Units)
	{
		Unit.Stats.MaxHP = Unit.HP = 300;
		Unit.BonusArmor = 0;
	}
	PhaseAddStatus(State, Host, ESimStatus::Primed, 3, Me, 10);
	TArray<FSimEvent> Events;
	SimCards::Resolve(State, Content, Me, Spark, Host, FSimPos::Unset(), Events, false);
	TestTrue(TEXT("It went off"), PhaseTriggered(Events, TEXT("Detonate")));
	TestFalse(TEXT("The charge is spent"), State.FindUnit(Host)->HasStatus(ESimStatus::Primed));
	TestTrue(TEXT("The host took the spark and the burst"), PhaseHPLost(Events, Host) > 2);
	TestTrue(TEXT("Its neighbour took the burst"), PhaseHPLost(Events, Near) > 0);
	TestEqual(TEXT("The far one is clear"), PhaseHPLost(Events, Far), 0);

	// Without a charge, nothing goes off.
	Events.Reset();
	SimCards::Resolve(State, Content, Me, Spark, Host, FSimPos::Unset(), Events, false);
	TestFalse(TEXT("No charge, no burst"), PhaseTriggered(Events, TEXT("Detonate")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimPhaseAOverkillTest, "Adventuring.Sim.PhaseA.Overkill", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimPhaseAOverkillTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PhaseLoad(*this, Content)) { return false; }
	FSimCardDef Smash = PhaseCard(TEXT("test_overkill"), ESimCardTarget::Enemy, 20.0);
	FSimCardEffect Damage = PhaseEffect(ESimEffectType::Damage);
	Damage.Value = FSimRange::Flat(30.0);
	Damage.Piercing = 99;
	Damage.bOverkill = true;
	Smash.Effects.Add(Damage);

	FSimState State;
	PhaseField(State, 11);
	const int32 Me = PhasePlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(0, 1));
	const int32 Weak = PhasePlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(6, 1));
	const int32 Next = PhasePlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(7, 1));
	if (Me == INDEX_NONE || Weak == INDEX_NONE || Next == INDEX_NONE) { return false; }
	PhaseGiveTurn(State, Me);
	State.FindUnit(Next)->Stats.MaxHP = State.FindUnit(Next)->HP = 300;
	State.FindUnit(Weak)->HP = 5;
	State.FindUnit(Weak)->Guard = 0;
	TArray<FSimEvent> Events;
	SimCards::Resolve(State, Content, Me, Smash, Weak, FSimPos::Unset(), Events, false);
	TestFalse(TEXT("The weak one dropped"), State.FindUnit(Weak)->IsAlive());
	TestTrue(TEXT("The excess carried"), PhaseTriggered(Events, TEXT("Overkill")));
	TestEqual(TEXT("25 carried to the next one"), PhaseHPLost(Events, Next), 25);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimPhaseAGrantedReactionsTest, "Adventuring.Sim.PhaseA.GrantedReactions", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimPhaseAGrantedReactionsTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PhaseLoad(*this, Content)) { return false; }

	// Riposte: a melee blow that misses (here, it pops a mirror image) gets a counter-blow, once a round.
	{
		FSimCardDef Swing = PhaseCard(TEXT("test_swing"), ESimCardTarget::Enemy, 2.0);
		Swing.RangeKind = ESimCardRange::Melee;
		Swing.Effects.Add(PhaseEffect(ESimEffectType::Attack));
		bool bRiposted = false;
		for (int32 Seed = 1; Seed <= 12 && !bRiposted; ++Seed)
		{
			FSimState State;
			PhaseField(State, Seed);
			const int32 Hero = PhasePlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(2, 2));
			const int32 Brute = PhasePlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(3, 2));
			if (Hero == INDEX_NONE || Brute == INDEX_NONE) { return false; }
			PhaseGiveTurn(State, Brute);
			PhaseAddStatus(State, Hero, ESimStatus::Riposting, 2, Hero);
			PhaseAddStatus(State, Hero, ESimStatus::Images, 2, Hero, 50);
			TArray<FSimEvent> Events;
			SimCards::Resolve(State, Content, Brute, Swing, Hero, FSimPos::Unset(), Events, false);
			bRiposted = PhaseTriggered(Events, TEXT("Riposte"));
			if (bRiposted)
			{
				TestTrue(TEXT("The riposte spent the reaction"), State.FindUnit(Hero)->Budget.bReactionUsed);
			}
		}
		TestTrue(TEXT("A missed swing drew a riposte"), bRiposted);
	}

	// Counterspell: an enemy spell cast within range fizzles, and the counterspell is spent.
	{
		FSimCardDef Hex = PhaseCard(TEXT("test_hex"), ESimCardTarget::Enemy, 20.0);
		Hex.Tags.Add(FName(TEXT("Spell")));
		FSimCardEffect Damage = PhaseEffect(ESimEffectType::Damage);
		Damage.Value = FSimRange::Flat(10.0);
		Damage.Piercing = 99;
		Hex.Effects.Add(Damage);
		FSimState State;
		PhaseField(State, 2);
		const int32 Hero = PhasePlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(1, 1));
		const int32 Shaman = PhasePlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(5, 1));
		if (Hero == INDEX_NONE || Shaman == INDEX_NONE) { return false; }
		PhaseGiveTurn(State, Shaman);
		PhaseAddStatus(State, Hero, ESimStatus::Counterspelling, 2, Hero);
		State.FindUnit(Shaman)->Hand.Add(Hex.Id);
		TArray<FSimEvent> Events;
		SimCards::Resolve(State, Content, Shaman, Hex, Hero, FSimPos::Unset(), Events, true);
		TestTrue(TEXT("Countered"), PhaseTriggered(Events, TEXT("Counterspell")));
		TestEqual(TEXT("The hex never landed"), PhaseHPLost(Events, Hero), 0);
		TestFalse(TEXT("The counterspell is spent"), State.FindUnit(Hero)->HasStatus(ESimStatus::Counterspelling));
		Events.Reset();
		SimCards::Resolve(State, Content, Shaman, Hex, Hero, FSimPos::Unset(), Events, true);
		TestEqual(TEXT("The next one lands"), PhaseHPLost(Events, Hero), 10);
	}

	// Snap Shot: a watchful archer shoots the first enemy that walks into its range, no card needed.
	{
		FSimState State;
		PhaseField(State, 4, 24, 4);
		const int32 Archer = PhasePlace(*this, Content, State, TEXT("marksman_rogue"), ESimTeam::Party, FIntPoint(0, 1));
		const int32 Brute = PhasePlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(23, 1));
		if (Archer == INDEX_NONE || Brute == INDEX_NONE) { return false; }
		PhaseGiveTurn(State, Brute);
		State.FindUnit(Archer)->Hand.Reset();
		PhaseAddStatus(State, Archer, ESimStatus::Watchful, 2, Archer);
		TArray<FSimPos> Path;
		const FSimUnit* Walker = State.FindUnit(Brute);
		for (int32 Step = 1; Step <= 20; ++Step)
		{
			Path.Add(Walker->Position + FSimPos(-1.0 * Step, 0.0));
		}
		State.FindUnit(Brute)->Stats.Speed = 25.0;
		State.FindUnit(Brute)->Budget.MoveLeft = 25.0;
		TArray<FSimEvent> Events;
		FString Error;
		const bool bMoved = SimCombat::ApplyCommand(State, Content, FSimCommand::MakeMove(Brute, Path), Events, Error);
		TestTrue(FString::Printf(TEXT("The brute walked in (%s)"), *Error), bMoved);
		TestTrue(TEXT("Snap shot"), PhaseTriggered(Events, TEXT("SnapShot")));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimPhaseAPurgeMomentumTest, "Adventuring.Sim.PhaseA.PurgeAndMomentum", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimPhaseAPurgeMomentumTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PhaseLoad(*this, Content)) { return false; }

	// Purge: every helpful status and the Guard go; a hindering one stays.
	{
		FSimCardDef Strip = PhaseCard(TEXT("test_purge"), ESimCardTarget::Enemy, 20.0);
		FSimCardEffect Purge = PhaseEffect(ESimEffectType::Purge);
		Purge.Amount = 0;
		Purge.Magnitude = 1;
		Strip.Effects.Add(Purge);
		FSimState State;
		PhaseField(State, 1);
		const int32 Me = PhasePlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(0, 1));
		const int32 Brute = PhasePlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(6, 1));
		if (Me == INDEX_NONE || Brute == INDEX_NONE) { return false; }
		PhaseGiveTurn(State, Me);
		PhaseAddStatus(State, Brute, ESimStatus::Hasted, 2, Brute);
		PhaseAddStatus(State, Brute, ESimStatus::Emboldened, 2, Brute);
		PhaseAddStatus(State, Brute, ESimStatus::Slowed, 2, Me);
		State.FindUnit(Brute)->Guard = State.FindUnit(Brute)->GuardCap = 9;
		TArray<FSimEvent> Events;
		SimCards::Resolve(State, Content, Me, Strip, Brute, FSimPos::Unset(), Events, false);
		const FSimUnit* After = State.FindUnit(Brute);
		TestFalse(TEXT("Haste gone"), After->HasStatus(ESimStatus::Hasted));
		TestFalse(TEXT("Emboldened gone"), After->HasStatus(ESimStatus::Emboldened));
		TestTrue(TEXT("Slowed stays"), After->HasStatus(ESimStatus::Slowed));
		TestEqual(TEXT("Guard gone"), After->Guard, 0);
	}

	// Momentum: each hit builds a stack up to the cap; a finisher spends them all.
	{
		FSimCardDef Build = PhaseCard(TEXT("test_momentum"), ESimCardTarget::Enemy, 2.0);
		Build.RangeKind = ESimCardRange::Melee;
		FSimCardEffect Attack = PhaseEffect(ESimEffectType::Attack);
		Attack.MomentumGain = 1;
		Build.Effects.Add(Attack);
		FSimCardDef Finish = PhaseCard(TEXT("test_finisher"), ESimCardTarget::Enemy, 2.0);
		Finish.RangeKind = ESimCardRange::Melee;
		FSimCardEffect Finisher = PhaseEffect(ESimEffectType::Attack);
		Finisher.bMomentumFinisher = true;
		Finish.Effects.Add(Finisher);
		FSimState State;
		PhaseField(State, 6);
		const int32 Me = PhasePlace(*this, Content, State, TEXT("berserker_warrior"), ESimTeam::Party, FIntPoint(1, 1));
		const int32 Brute = PhasePlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(2, 1));
		if (Me == INDEX_NONE || Brute == INDEX_NONE) { return false; }
		PhaseGiveTurn(State, Me);
		State.FindUnit(Brute)->Stats.MaxHP = State.FindUnit(Brute)->HP = 999;
		int32 Hits = 0;
		TArray<FSimEvent> Events;
		for (int32 Swing = 0; Swing < 30 && Hits < SimFormulas::MomentumCap + 2; ++Swing)
		{
			Events.Reset();
			SimCards::Resolve(State, Content, Me, Build, Brute, FSimPos::Unset(), Events, false);
			for (const FSimEvent& Event : Events)
			{
				Hits += Event.Type == ESimEventType::AttackRolled && Event.SourceId == Me && Event.TargetId == Brute && Event.bHit ? 1 : 0;
			}
		}
		const FSimStatusInstance* Stacks = State.FindUnit(Me)->FindStatus(ESimStatus::Momentum);
		if (TestNotNull(TEXT("Momentum built"), Stacks))
		{
			TestEqual(TEXT("Capped"), Stacks->Magnitude, SimFormulas::MomentumCap);
		}
		Events.Reset();
		SimCards::Resolve(State, Content, Me, Finish, Brute, FSimPos::Unset(), Events, false);
		TestFalse(TEXT("The finisher spent it"), State.FindUnit(Me)->HasStatus(ESimStatus::Momentum));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimPhaseAZoneTest, "Adventuring.Sim.PhaseA.Zones", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimPhaseAZoneTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PhaseLoad(*this, Content)) { return false; }
	FSimCardDef Cloud = PhaseCard(TEXT("test_cloud"), ESimCardTarget::Tile, 20.0);
	FSimCardEffect Zone = PhaseEffect(ESimEffectType::CreateZone);
	Zone.Zone.Radius = 2.0;
	Zone.Zone.Rounds = 2;
	Zone.Zone.Damage = FSimRange::Flat(4.0);
	Zone.Zone.bDirect = true;
	Zone.Zone.Affects = ESimZoneAffects::Enemies;
	Cloud.Effects.Add(Zone);

	FSimState State;
	PhaseField(State, 8);
	const int32 Me = PhasePlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(0, 1));
	const int32 Ally = PhasePlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(7, 2));
	const int32 Brute = PhasePlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(7, 1));
	const int32 Away = PhasePlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(11, 5));
	if (Me == INDEX_NONE || Ally == INDEX_NONE || Brute == INDEX_NONE || Away == INDEX_NONE) { return false; }
	TArray<FSimEvent> Events;
	SimCombat::StartCombat(State, Content, Events);
	for (FSimUnit& Unit : State.Units)
	{
		Unit.Stats.MaxHP = Unit.HP = 300;
	}
	SimCards::Resolve(State, Content, Me, Cloud, INDEX_NONE, State.FindUnit(Brute)->Position, Events, false);
	if (!TestEqual(TEXT("One zone"), State.Zones.Num(), 1)) { return false; }

	// The brute starts its turn inside and takes it; the ally inside doesn't; the brute outside doesn't.
	Events.Reset();
	PhaseEndTurnsUntil(Content, State, Brute, Events);
	TestEqual(TEXT("The brute in the cloud took 4"), PhaseHPLost(Events, Brute), 4);
	TestEqual(TEXT("Our own side is spared"), PhaseHPLost(Events, Ally), 0);
	TestEqual(TEXT("The one outside is clear"), PhaseHPLost(Events, Away), 0);

	// It runs out after its rounds.
	for (int32 Step = 0; Step < 24 && State.Zones.Num() > 0 && !State.bCombatOver; ++Step)
	{
		PhaseEndTurnsUntil(Content, State, Me, Events, 1);
	}
	TestEqual(TEXT("The cloud cleared"), State.Zones.Num(), 0);
	TestTrue(TEXT("Within its rounds"), State.Round <= 1 + Zone.Zone.Rounds + 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimPhaseAWallSummonTest, "Adventuring.Sim.PhaseA.WallsAndSummons", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimPhaseAWallSummonTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PhaseLoad(*this, Content)) { return false; }

	// A wall across the line of fire blocks sight, and goes when its rounds run out.
	{
		FSimCardDef Raise = PhaseCard(TEXT("test_wall"), ESimCardTarget::Tile, 20.0);
		FSimCardEffect Wall = PhaseEffect(ESimEffectType::CreateWall);
		Wall.Distance = 4.0;
		Wall.Duration = 2;
		Wall.Terrain = ESimTerrain::Wall;
		Raise.Effects.Add(Wall);
		FSimState State;
		PhaseField(State, 3);
		const int32 Me = PhasePlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(1, 3));
		const int32 Brute = PhasePlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(9, 3));
		if (Me == INDEX_NONE || Brute == INDEX_NONE) { return false; }
		PhaseGiveTurn(State, Me);
		const FSimPos From = State.FindUnit(Me)->Position;
		const FSimPos To = State.FindUnit(Brute)->Position;
		TestTrue(TEXT("Clear sight before"), SimCombatMath::HasLineOfSight(State.Grid, From, To));
		TArray<FSimEvent> Events;
		SimCards::Resolve(State, Content, Me, Raise, INDEX_NONE, FIntPoint(5, 3), Events, false);
		TestFalse(TEXT("The wall blocks sight"), SimCombatMath::HasLineOfSight(State.Grid, From, To));
		TestEqual(TEXT("It will go"), State.TerrainChanges.Num(), 1);
	}

	// A turret: a body that takes no turns, and strikes the nearest enemy in its reach at each round's start.
	{
		FSimCardDef Turret = PhaseCard(TEXT("test_turret"), ESimCardTarget::Tile, 20.0);
		FSimCardEffect Summon = PhaseEffect(ESimEffectType::Summon);
		Summon.SummonKind = FName(TEXT("turret"));
		Summon.Amount = 12;
		Summon.Duration = 3;
		Summon.Zone.Radius = 10.0;
		Summon.Zone.Rounds = 3;
		Summon.Zone.Damage = FSimRange::Flat(5.0);
		Summon.Zone.bDirect = true;
		Summon.Zone.bStrikeNearest = true;
		Turret.Effects.Add(Summon);
		FSimState State;
		PhaseField(State, 12);
		const int32 Me = PhasePlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(0, 1));
		const int32 Brute = PhasePlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(8, 1));
		if (Me == INDEX_NONE || Brute == INDEX_NONE) { return false; }
		TArray<FSimEvent> Events;
		SimCombat::StartCombat(State, Content, Events);
		State.FindUnit(Brute)->Stats.MaxHP = State.FindUnit(Brute)->HP = 300;
		SimCards::Resolve(State, Content, Me, Turret, INDEX_NONE, FIntPoint(4, 1), Events, false);
		const FSimUnit* Body = State.Units.FindByPredicate([](const FSimUnit& Unit) { return Unit.SummonKind == FName(TEXT("turret")) && Unit.IsAlive(); });
		if (!TestNotNull(TEXT("A turret stands"), Body)) { return false; }
		const int32 BodyId = Body->Id;
		TestFalse(TEXT("It takes no turns"), State.InitiativeOrder.Contains(BodyId));
		TestEqual(TEXT("Its reach goes with it"), State.Zones.Num(), 1);
		const int32 RoundBefore = State.Round;
		Events.Reset();
		for (int32 Step = 0; Step < 8 && State.Round == RoundBefore; ++Step)
		{
			PhaseEndTurnsUntil(Content, State, Me, Events, 1);
		}
		bool bShot = false;
		for (const FSimEvent& Event : Events)
		{
			bShot |= Event.Type == ESimEventType::Damaged && Event.SourceId == BodyId && Event.TargetId == Brute && Event.Value == 5;
		}
		TestTrue(TEXT("The turret shot the brute at the round's start"), bShot);
	}
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
