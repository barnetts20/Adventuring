// Adventuring - automation tests for class resources (Fury) and class paths.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimCardDefs.h"
#include "SimCards.h"
#include "SimCombat.h"
#include "SimCombatMath.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimFormulas.h"
#include "SimGrid.h"
#include "SimState.h"
#include "SimTypes.h"
#include "SimUnit.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	bool PathTestLoadContent(FAutomationTestBase& Test, FSimContent& OutContent)
	{
		TArray<FString> Errors;
		const bool bLoaded = FSimContentLoader::LoadFromDirectory(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")), OutContent, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return bLoaded;
	}

	int32 PathTestPlace(FAutomationTestBase& Test, const FSimContent& Content, FSimState& State, const TCHAR* TemplateId,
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

	/** Mid-combat: UnitId's turn is open, everyone has a fresh budget and has already taken TurnsTaken turns. */
	void PathTestGiveTurn(FSimState& State, int32 UnitId, int32 TurnsTaken)
	{
		State.bCombatStarted = true;
		State.bCombatOver = false;
		State.Round = FMath::Max(1, TurnsTaken);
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
			Unit.TurnsTaken = TurnsTaken;
		}
	}

	/** Lots of HP so a big hit can't end the fight mid-test. */
	void PathTestToughen(FSimState& State, int32 UnitId)
	{
		FSimUnit* Unit = State.FindUnit(UnitId);
		Unit->Stats.MaxHP = 500;
		Unit->HP = 500;
	}

	const FSimEvent* PathTestFind(const TArray<FSimEvent>& Events, ESimEventType Type, int32 SourceId = INDEX_NONE)
	{
		for (const FSimEvent& Event : Events)
		{
			if (Event.Type == Type && (SourceId == INDEX_NONE || Event.SourceId == SourceId))
			{
				return &Event;
			}
		}
		return nullptr;
	}

	/** Takes every reaction except the defender's own (keeps damage simple). Returns the events. */
	bool PathTestAttack(FSimState& State, const FSimContent& Content, int32 AttackerId, int32 TargetId, TArray<FSimEvent>& OutEvents)
	{
		FSimCommand Command = FSimCommand::MakeAttack(AttackerId, TargetId);
		FString Error;
		for (int32 Guard = 0; Guard < 16; ++Guard)
		{
			FSimDecision Decision;
			const ESimApplyResult Result = SimCombat::ApplyCommandEx(State, Content, Command, OutEvents, Error, Decision);
			if (Result != ESimApplyResult::NeedsDecision)
			{
				return Result == ESimApplyResult::Applied;
			}
			Command.ReactionAnswers.Add(INDEX_NONE);
		}
		return false;
	}

	/**
	 * Builds a fresh state per seed with Setup, then attacks until an attack lands damage.
	 * Returns false (and fails the test) if no seed lands one.
	 */
	template <typename SetupType>
	bool PathTestFindLandedHit(FAutomationTestBase& Test, const FSimContent& Content, SetupType&& Setup, FSimState& OutState,
		TArray<FSimEvent>& OutEvents, int32& OutAttacker, int32& OutTarget)
	{
		for (uint64 Seed = 1; Seed < 300; ++Seed)
		{
			FSimState State;
			if (!Setup(Seed, State, OutAttacker, OutTarget))
			{
				return false;
			}
			TArray<FSimEvent> Events;
			PathTestAttack(State, Content, OutAttacker, OutTarget, Events);
			// The first swing must land: later swings (extra attacks, the off hand) don't get the path bonus.
			const FSimEvent* FirstSwing = PathTestFind(Events, ESimEventType::AttackRolled, OutAttacker);
			const FSimEvent* Damage = PathTestFind(Events, ESimEventType::Damaged, OutAttacker);
			if (FirstSwing && FirstSwing->bHit && Damage && Damage->Value > 0)
			{
				OutState = State;
				OutEvents = Events;
				return true;
			}
		}
		Test.AddError(TEXT("No seed landed a hit"));
		return false;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimPathContentTest, "Adventuring.Sim.Paths.Content", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimPathContentTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PathTestLoadContent(*this, Content))
	{
		return false;
	}
	FSimState State;
	State.Grid.Init(SimGeo::Tiles(4), SimGeo::Tiles(1));
	const int32 Guardian = PathTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(0, 0));
	const int32 Berserker = PathTestPlace(*this, Content, State, TEXT("berserker_warrior"), ESimTeam::Party, FIntPoint(1, 0));
	const int32 Assassin = PathTestPlace(*this, Content, State, TEXT("assassin_rogue"), ESimTeam::Party, FIntPoint(2, 0));
	const int32 Marksman = PathTestPlace(*this, Content, State, TEXT("marksman_rogue"), ESimTeam::Party, FIntPoint(3, 0));
	if (Guardian == INDEX_NONE || Berserker == INDEX_NONE || Assassin == INDEX_NONE || Marksman == INDEX_NONE)
	{
		return false;
	}
	const FSimUnit& G = *State.FindUnit(Guardian);
	TestTrue(TEXT("Guardian path"), G.Path == ESimPath::ProtectiveInstinct);
	TestTrue(TEXT("The Guardian path grants Protective Instinct"), G.HasReaction(ESimReaction::ProtectiveInstinct));
	TestTrue(TEXT("Warriors Parry"), G.HasReaction(ESimReaction::Parry));
	TestEqual(TEXT("Fury cap is 8 + Might modifier"), G.ResourceMax, 8 + G.Attributes.Modifier(ESimAttribute::Might));
	TestEqual(TEXT("Fury on landing melee damage"), G.ResourceOnMeleeHit, 2);
	TestEqual(TEXT("Fury on taking damage"), G.ResourceOnDamaged, 1);
	TestTrue(TEXT("Berserker path"), State.FindUnit(Berserker)->Path == ESimPath::RecklessImpulse);
	TestFalse(TEXT("Only the Guardian has Protective Instinct"), State.FindUnit(Berserker)->HasReaction(ESimReaction::ProtectiveInstinct));
	TestTrue(TEXT("Assassin path"), State.FindUnit(Assassin)->Path == ESimPath::ExploitOpening);
	TestTrue(TEXT("Marksman path"), State.FindUnit(Marksman)->Path == ESimPath::SteadyAim);
	TestEqual(TEXT("Rogues don't build Fury"), State.FindUnit(Marksman)->ResourceOnMeleeHit, 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimPathFuryTest, "Adventuring.Sim.Paths.Fury", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimPathFuryTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PathTestLoadContent(*this, Content))
	{
		return false;
	}

	// Dealing melee damage.
	{
		auto Setup = [this, &Content](uint64 Seed, FSimState& State, int32& Attacker, int32& Target)
		{
			State.Grid.Init(SimGeo::Tiles(4), SimGeo::Tiles(3));
			State.SeedRng(Seed);
			Attacker = PathTestPlace(*this, Content, State, TEXT("berserker_warrior"), ESimTeam::Party, FIntPoint(1, 1));
			Target = PathTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(2, 1));
			if (Attacker == INDEX_NONE || Target == INDEX_NONE)
			{
				return false;
			}
			PathTestToughen(State, Target);
			PathTestGiveTurn(State, Attacker, 2);
			State.FindUnit(Attacker)->ResourceCurrent = 0;
			return true;
		};
		FSimState State;
		TArray<FSimEvent> Events;
		int32 Attacker = INDEX_NONE;
		int32 Target = INDEX_NONE;
		if (PathTestFindLandedHit(*this, Content, Setup, State, Events, Attacker, Target))
		{
			TestEqual(TEXT("Landing melee damage builds 2 Fury"), State.FindUnit(Attacker)->ResourceCurrent, 2);
		}
	}

	// Taking damage (the brute attacks; the berserker passes on Parry).
	{
		auto Setup = [this, &Content](uint64 Seed, FSimState& State, int32& Attacker, int32& Target)
		{
			State.Grid.Init(SimGeo::Tiles(4), SimGeo::Tiles(3));
			State.SeedRng(Seed);
			Target = PathTestPlace(*this, Content, State, TEXT("berserker_warrior"), ESimTeam::Party, FIntPoint(1, 1));
			Attacker = PathTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(2, 1));
			if (Attacker == INDEX_NONE || Target == INDEX_NONE)
			{
				return false;
			}
			PathTestToughen(State, Target);
			PathTestGiveTurn(State, Attacker, 2);
			State.FindUnit(Target)->ResourceCurrent = 0;
			return true;
		};
		FSimState State;
		TArray<FSimEvent> Events;
		int32 Attacker = INDEX_NONE;
		int32 Target = INDEX_NONE;
		if (PathTestFindLandedHit(*this, Content, Setup, State, Events, Attacker, Target))
		{
			TestEqual(TEXT("Taking damage builds 1 Fury"), State.FindUnit(Target)->ResourceCurrent, 1);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimPathExploitOpeningTest, "Adventuring.Sim.Paths.ExploitOpening", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimPathExploitOpeningTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PathTestLoadContent(*this, Content))
	{
		return false;
	}

	// Mode 0: the brute hasn't acted yet. Mode 1: it has, and nobody helps. Mode 2: it has, and an ally stands next to it.
	// Mode 3: it has, but faces away from the Assassin (attack from behind). Mode 4: it faces sideways (a flank isn't behind).
	// Mode 5: the Assassin attacks from Hidden (an ambush): the opening plus one more [W].
	// Modes 6 and 7: it has acted and nobody helps, but it's Rooted (6) or Stunned (7): control is an opening.
	for (int32 Mode = 0; Mode < 8; ++Mode)
	{
		auto Setup = [this, &Content, Mode](uint64 Seed, FSimState& State, int32& Attacker, int32& Target)
		{
			State.Grid.Init(SimGeo::Tiles(5), SimGeo::Tiles(3));
			State.SeedRng(Seed);
			Attacker = PathTestPlace(*this, Content, State, TEXT("assassin_rogue"), ESimTeam::Party, FIntPoint(1, 1));
			Target = PathTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(2, 1));
			if (Mode == 2 && PathTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(3, 1)) == INDEX_NONE)
			{
				return false;
			}
			if (Attacker == INDEX_NONE || Target == INDEX_NONE)
			{
				return false;
			}
			PathTestToughen(State, Target);
			PathTestGiveTurn(State, Attacker, 2);
			State.FindUnit(Target)->TurnsTaken = Mode == 0 ? 0 : 2;
			if (Mode == 3)
			{
				State.FindUnit(Target)->Facing = FSimPos(1.0, 0.0); // Assassin at (1,1) is directly behind
			}
			else if (Mode == 4)
			{
				State.FindUnit(Target)->Facing = FSimPos(0.0, 1.0); // Assassin is on its side
			}
			else if (Mode == 5)
			{
				FSimStatusInstance Hidden;
				Hidden.Status = ESimStatus::Hidden;
				Hidden.Duration = 1;
				Hidden.SourceId = Attacker;
				State.FindUnit(Attacker)->Statuses.Add(Hidden);
			}
			else if (Mode == 6 || Mode == 7)
			{
				FSimStatusInstance Control;
				Control.Status = Mode == 6 ? ESimStatus::Rooted : ESimStatus::Stunned;
				Control.Duration = 2;
				Control.SourceId = Attacker;
				State.FindUnit(Target)->Statuses.Add(Control);
			}
			return true;
		};
		FSimState State;
		TArray<FSimEvent> Events;
		int32 Attacker = INDEX_NONE;
		int32 Target = INDEX_NONE;
		if (!PathTestFindLandedHit(*this, Content, Setup, State, Events, Attacker, Target))
		{
			return false;
		}
		const FSimEvent* Triggered = PathTestFind(Events, ESimEventType::PathTriggered, Attacker);
		if (Mode == 1 || Mode == 4)
		{
			TestNull(FString::Printf(TEXT("No opening, no bonus (mode %d)"), Mode), Triggered);
			TestFalse(TEXT("Bonus still available"), State.FindUnit(Attacker)->Budget.bPathBonusUsed);
		}
		else
		{
			// Hidden (mode 5) and a Rooted or Stunned target (modes 6 and 7) each add one more sneak die.
			const int32 ExpectedDice = SimFormulas::SneakDice(1) + (Mode >= 5 ? 1 : 0);
			TestTrue(FString::Printf(TEXT("Opening (mode %d) adds +%dd6 sneak"), Mode, ExpectedDice),
				Triggered && Triggered->Value == ExpectedDice && Triggered->Name == FName(TEXT("ExploitOpening")));
			TestTrue(TEXT("Once per turn"), State.FindUnit(Attacker)->Budget.bPathBonusUsed);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimPathSteadyAimTest, "Adventuring.Sim.Paths.SteadyAim", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimPathSteadyAimTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PathTestLoadContent(*this, Content))
	{
		return false;
	}

	// Mode 0: hasn't moved. Mode 1: moved on flat ground. Mode 2: moved, but on higher ground.
	// Modes 3 and 4: moved on flat ground, but the target is Marked (3) or Slowed (4).
	for (int32 Mode = 0; Mode < 5; ++Mode)
	{
		auto Setup = [this, &Content, Mode](uint64 Seed, FSimState& State, int32& Attacker, int32& Target)
		{
			// Mode 2 stands the marksman on a square of high ground.
			FString MapError;
			FSimGrid::FromAscii({ FString(Mode == 2 ? TEXT("^.......") : TEXT("........")) }, State.Grid, MapError);
			State.SeedRng(Seed);
			Attacker = PathTestPlace(*this, Content, State, TEXT("marksman_rogue"), ESimTeam::Party, FIntPoint(0, 0));
			Target = PathTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(5, 0));
			if (Attacker == INDEX_NONE || Target == INDEX_NONE)
			{
				return false;
			}
			PathTestToughen(State, Target);
			PathTestGiveTurn(State, Attacker, 2);
			State.FindUnit(Attacker)->Budget.bMovedThisTurn = Mode != 0;
			if (Mode == 3 || Mode == 4)
			{
				FSimStatusInstance Status;
				Status.Status = Mode == 3 ? ESimStatus::Marked : ESimStatus::Slowed;
				Status.Duration = 2;
				Status.SourceId = Attacker;
				State.FindUnit(Target)->Statuses.Add(Status);
			}
			return true;
		};
		FSimState State;
		TArray<FSimEvent> Events;
		int32 Attacker = INDEX_NONE;
		int32 Target = INDEX_NONE;
		if (!PathTestFindLandedHit(*this, Content, Setup, State, Events, Attacker, Target))
		{
			return false;
		}
		const FSimEvent* Triggered = PathTestFind(Events, ESimEventType::PathTriggered, Attacker);
		if (Mode == 1)
		{
			TestNull(TEXT("Moved on flat ground: no bonus"), Triggered);
		}
		else
		{
			// A Marked or Slowed target (modes 3 and 4) adds one more [W].
			const int32 ExpectedDice = SimFormulas::PathBonusWeaponDice(ESimPath::SteadyAim, 1) + (Mode >= 3 ? 1 : 0);
			TestTrue(FString::Printf(TEXT("Steady Aim (mode %d) adds +%d[W]"), Mode, ExpectedDice),
				Triggered && Triggered->Name == FName(TEXT("SteadyAim")) && Triggered->Value == ExpectedDice);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimPathRecklessImpulseTest, "Adventuring.Sim.Paths.RecklessImpulse", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimPathRecklessImpulseTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PathTestLoadContent(*this, Content))
	{
		return false;
	}
	const FName Swing(TEXT("reckless_swing"));
	const FName Cleave(TEXT("cleave"));

	FSimState Start;
	Start.Grid.Init(SimGeo::Tiles(4), SimGeo::Tiles(3));
	Start.SeedRng(3);
	const int32 Berserker = PathTestPlace(*this, Content, Start, TEXT("berserker_warrior"), ESimTeam::Party, FIntPoint(1, 1));
	const int32 Brute = PathTestPlace(*this, Content, Start, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(2, 1));
	if (Berserker == INDEX_NONE || Brute == INDEX_NONE)
	{
		return false;
	}
	PathTestToughen(Start, Brute);
	Start.FindUnit(Berserker)->Hand = { Swing, Cleave };

	// Mode 0: first turn of the fight. Mode 1: a later turn, nothing fresh. Mode 2: a later turn, Cleave freshly drawn.
	for (int32 Mode = 0; Mode < 3; ++Mode)
	{
		FSimState State = Start;
		PathTestGiveTurn(State, Berserker, Mode == 0 ? 1 : 3);
		if (Mode == 2)
		{
			State.FindUnit(Berserker)->FreshDraws = { Cleave };
		}
		TArray<FSimEvent> Events;
		FString Error;
		TestTrue(TEXT("First primary card plays"),
			SimCombat::ApplyCommand(State, Content, FSimCommand::MakePlayCard(Berserker, Swing, Brute), Events, Error));
		const bool bSecond = SimCombat::ApplyCommand(State, Content, FSimCommand::MakePlayCard(Berserker, Cleave, Brute), Events, Error);
		if (Mode == 1)
		{
			TestFalse(TEXT("Later turn: no second primary"), bSecond);
		}
		else
		{
			TestTrue(FString::Printf(TEXT("Mode %d: second primary as a bonus action (%s)"), Mode, *Error), bSecond);
			TestTrue(TEXT("It used the bonus slot"), State.FindUnit(Berserker)->Budget.bBonusUsed);
		}
	}

	// Other paths don't get it.
	{
		FSimState State = Start;
		State.FindUnit(Berserker)->Path = ESimPath::None;
		PathTestGiveTurn(State, Berserker, 1);
		TArray<FSimEvent> Events;
		FString Error;
		SimCombat::ApplyCommand(State, Content, FSimCommand::MakePlayCard(Berserker, Swing, Brute), Events, Error);
		TestFalse(TEXT("Without the path, one primary a turn"),
			SimCombat::ApplyCommand(State, Content, FSimCommand::MakePlayCard(Berserker, Cleave, Brute), Events, Error));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimPathGuardianZoneTest, "Adventuring.Sim.Paths.GuardianZone", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimPathGuardianZoneTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PathTestLoadContent(*this, Content))
	{
		return false;
	}

	FSimState State;
	State.Grid.Init(SimGeo::Tiles(7), SimGeo::Tiles(3));
	State.SeedRng(5);
	const int32 Guardian = PathTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(1, 1));
	const int32 Assassin = PathTestPlace(*this, Content, State, TEXT("assassin_rogue"), ESimTeam::Party, FIntPoint(3, 1));
	const int32 Berserker = PathTestPlace(*this, Content, State, TEXT("berserker_warrior"), ESimTeam::Party, FIntPoint(6, 1));
	const int32 Brute = PathTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(2, 1));
	const int32 FarBrute = PathTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(5, 1));
	if (Guardian == INDEX_NONE || Assassin == INDEX_NONE || Berserker == INDEX_NONE || Brute == INDEX_NONE || FarBrute == INDEX_NONE)
	{
		return false;
	}

	const FSimUnit& B = *State.FindUnit(Brute);
	TestTrue(TEXT("Next to the Guardian, swinging at someone else"), SimCombatMath::InGuardianZone(State, B, *State.FindUnit(Assassin)));
	TestFalse(TEXT("Swinging at the Guardian is fine"), SimCombatMath::InGuardianZone(State, B, *State.FindUnit(Guardian)));
	TestFalse(TEXT("Away from the Guardian"), SimCombatMath::InGuardianZone(State, *State.FindUnit(FarBrute), *State.FindUnit(Berserker)));
	TestFalse(TEXT("The Guardian's allies aren't held"), SimCombatMath::InGuardianZone(State, *State.FindUnit(Assassin), B));

	// The zone also covers an ally standing next to the Guardian, against attackers anywhere (an archer shooting the Magus behind it).
	{
		FSimState Cover = State;
		const int32 Magus = PathTestPlace(*this, Content, Cover, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(0, 0));
		const int32 Archer = PathTestPlace(*this, Content, Cover, TEXT("bandit_archer"), ESimTeam::Enemy, FIntPoint(6, 0));
		if (Magus == INDEX_NONE || Archer == INDEX_NONE)
		{
			return false;
		}
		TestTrue(TEXT("Shooting the Magus next to the Guardian"), SimCombatMath::InGuardianZone(Cover, *Cover.FindUnit(Archer), *Cover.FindUnit(Magus)));
		TestFalse(TEXT("Shooting someone away from the Guardian"), SimCombatMath::InGuardianZone(Cover, *Cover.FindUnit(Archer), *Cover.FindUnit(Berserker)));
	}

	// The penalty shows in the attack estimate: the same brute expects less against the Assassin with the Guardian next to it.
	const double Held = SimCards::EstimateBasicAttack(State, Content, B, *State.FindUnit(Assassin));
	State.FindUnit(Guardian)->Statuses.Empty();
	FSimStatusInstance Stun;
	Stun.Status = ESimStatus::Stunned;
	Stun.Duration = 1;
	State.FindUnit(Guardian)->Statuses.Add(Stun);
	TestFalse(TEXT("A stunned Guardian holds nobody"), SimCombatMath::InGuardianZone(State, B, *State.FindUnit(Assassin)));
	const double Free = SimCards::EstimateBasicAttack(State, Content, B, *State.FindUnit(Assassin));
	TestTrue(TEXT("The zone lowers the expected damage"), Held < Free);

	// Bosses ignore the zone.
	State.FindUnit(Brute)->Tier = ESimTier::Boss;
	TestFalse(TEXT("A boss ignores the zone"), SimCombatMath::InGuardianZone(State, *State.FindUnit(Brute), *State.FindUnit(Assassin)));
	State.FindUnit(Brute)->Tier = ESimTier::Standard;

	State.FindUnit(Guardian)->Statuses.Empty();
	State.FindUnit(Guardian)->HP = 0;
	TestFalse(TEXT("A downed Guardian holds nobody"), SimCombatMath::InGuardianZone(State, B, *State.FindUnit(Assassin)));
	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimPathAssassinStealthTest, "Adventuring.Sim.Paths.AssassinStealth", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimPathAssassinStealthTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PathTestLoadContent(*this, Content))
	{
		return false;
	}

	// Starts Hidden; nobody else does. Everyone faces the nearest enemy.
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(12), SimGeo::Tiles(3));
		State.SeedRng(5);
		const int32 Assassin = PathTestPlace(*this, Content, State, TEXT("assassin_rogue"), ESimTeam::Party, FIntPoint(0, 1));
		const int32 Guardian = PathTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(1, 1));
		const int32 Brute = PathTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(11, 1));
		if (Assassin == INDEX_NONE || Guardian == INDEX_NONE || Brute == INDEX_NONE)
		{
			return false;
		}
		TArray<FSimEvent> Events;
		SimCombat::StartCombat(State, Content, Events);
		TestTrue(TEXT("Assassin starts Hidden"), State.FindUnit(Assassin)->HasStatus(ESimStatus::Hidden));
		const FSimStatusInstance* Opening = State.FindUnit(Assassin)->FindStatus(ESimStatus::Hidden);
		TestTrue(TEXT("The opening Hidden lasts until the Assassin attacks"), Opening && !Opening->bTimed);
		TestFalse(TEXT("Guardian doesn't"), State.FindUnit(Guardian)->HasStatus(ESimStatus::Hidden));
		TestTrue(TEXT("Assassin faces the brute"), State.FindUnit(Assassin)->Facing == FSimPos(1.0, 0.0));
		TestTrue(TEXT("Brute faces the party"), State.FindUnit(Brute)->Facing == FSimPos(-1.0, 0.0));
	}

	// A melee kill hides the Assassin again (a second brute keeps the fight going).
	auto Setup = [this, &Content](uint64 Seed, FSimState& State, int32& Attacker, int32& Target)
	{
		State.Grid.Init(SimGeo::Tiles(12), SimGeo::Tiles(3));
		State.SeedRng(Seed);
		Attacker = PathTestPlace(*this, Content, State, TEXT("assassin_rogue"), ESimTeam::Party, FIntPoint(1, 1));
		Target = PathTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(2, 1));
		if (Attacker == INDEX_NONE || Target == INDEX_NONE
			|| PathTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(11, 1)) == INDEX_NONE)
		{
			return false;
		}
		PathTestGiveTurn(State, Attacker, 2);
		State.FindUnit(Target)->HP = 1;
		return true;
	};
	FSimState State;
	TArray<FSimEvent> Events;
	int32 Attacker = INDEX_NONE;
	int32 Target = INDEX_NONE;
	if (!PathTestFindLandedHit(*this, Content, Setup, State, Events, Attacker, Target))
	{
		return false;
	}
	TestFalse(TEXT("Target is down"), State.FindUnit(Target)->IsAlive());
	if (!SimFormulas::bKillHides)
	{
		// Playtest 1: kills no longer hide the Assassin; Vanish does that.
		TestFalse(TEXT("The kill doesn't hide the Assassin"), State.FindUnit(Attacker)->HasStatus(ESimStatus::Hidden));
		return true;
	}
	TestTrue(TEXT("The kill hides the Assassin"), State.FindUnit(Attacker)->HasStatus(ESimStatus::Hidden));
	const FSimStatusInstance* ReHide = State.FindUnit(Attacker)->FindStatus(ESimStatus::Hidden);
	TestTrue(TEXT("The kill's Hidden is timed"), ReHide && ReHide->bTimed);

	// It lasts through the enemies' turns and the Assassin's next turn, then wears off.
	FString EndError;
	TestTrue(TEXT("End the kill turn"), SimCombat::ApplyCommand(State, Content, FSimCommand::MakeEndTurn(Attacker), Events, EndError));
	TestTrue(TEXT("Still Hidden after its own turn ends"), State.FindUnit(Attacker)->HasStatus(ESimStatus::Hidden));
	PathTestGiveTurn(State, Attacker, 3);
	TestTrue(TEXT("End the next turn"), SimCombat::ApplyCommand(State, Content, FSimCommand::MakeEndTurn(Attacker), Events, EndError));
	TestFalse(TEXT("Gone after its next turn"), State.FindUnit(Attacker)->HasStatus(ESimStatus::Hidden));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimPathFuryActionTest, "Adventuring.Sim.Paths.FuryActions", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimPathFuryActionTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PathTestLoadContent(*this, Content))
	{
		return false;
	}

	FSimState State;
	State.Grid.Init(SimGeo::Tiles(6), SimGeo::Tiles(3));
	State.SeedRng(3);
	const int32 Berserker = PathTestPlace(*this, Content, State, TEXT("berserker_warrior"), ESimTeam::Party, FIntPoint(1, 0));
	const int32 Guardian = PathTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(1, 2));
	const int32 Assassin = PathTestPlace(*this, Content, State, TEXT("assassin_rogue"), ESimTeam::Party, FIntPoint(0, 1));
	const int32 Brute = PathTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(2, 0));
	if (Berserker == INDEX_NONE || Guardian == INDEX_NONE || Assassin == INDEX_NONE || Brute == INDEX_NONE)
	{
		return false;
	}
	PathTestToughen(State, Brute);
	TArray<FSimEvent> Events;
	FString Error;

	// Reckless Impulse: Fury Strike arms the next attack, once per turn.
	PathTestGiveTurn(State, Berserker, 2);
	State.FindUnit(Berserker)->ResourceCurrent = SimFormulas::FuryActionCost - 1;
	TestFalse(TEXT("One short isn't enough"), SimCombat::ApplyCommand(State, Content, FSimCommand::MakeFuryAction(Berserker), Events, Error));
	State.FindUnit(Berserker)->ResourceCurrent = 5;
	TestTrue(TEXT("Fury Strike"), SimCombat::ApplyCommand(State, Content, FSimCommand::MakeFuryAction(Berserker), Events, Error));
	TestEqual(TEXT("Costs FuryActionCost"), State.FindUnit(Berserker)->ResourceCurrent, 5 - SimFormulas::FuryActionCost);
	TestTrue(TEXT("Armed"), State.FindUnit(Berserker)->Budget.bFuryStrikeReady);
	TestTrue(TEXT("Fury action event"), PathTestFind(Events, ESimEventType::FuryAction, Berserker) != nullptr);
	State.FindUnit(Berserker)->ResourceCurrent = 5;
	TestFalse(TEXT("Once per turn"), SimCombat::ApplyCommand(State, Content, FSimCommand::MakeFuryAction(Berserker), Events, Error));
	PathTestAttack(State, Content, Berserker, Brute, Events);
	TestFalse(TEXT("The attack uses it up"), State.FindUnit(Berserker)->Budget.bFuryStrikeReady);

	// Protective Instinct: Taunting Throw, an attack at an enemy within 3 that Taunts on a hit, without a card or a slot.
	PathTestGiveTurn(State, Guardian, 2);
	State.FindUnit(Guardian)->ResourceCurrent = SimFormulas::FuryActionCost;
	TestFalse(TEXT("Taunting Throw needs a target"), SimCombat::ApplyCommand(State, Content, FSimCommand::MakeFuryAction(Guardian), Events, Error));
	TestFalse(TEXT("Not at an ally"), SimCombat::ApplyCommand(State, Content, FSimCommand::MakeFuryAction(Guardian, Assassin), Events, Error));
	TestEqual(TEXT("A refused throw costs nothing"), State.FindUnit(Guardian)->ResourceCurrent, SimFormulas::FuryActionCost);
	Events.Reset();
	const int32 HandBefore = State.FindUnit(Guardian)->Hand.Num();
	TestTrue(TEXT("Taunting Throw"), SimCombat::ApplyCommand(State, Content, FSimCommand::MakeFuryAction(Guardian, Brute), Events, Error));
	TestEqual(TEXT("Taunting Throw costs FuryActionCost"), State.FindUnit(Guardian)->ResourceCurrent < SimFormulas::FuryActionCost, true);
	const FSimEvent* Throw = PathTestFind(Events, ESimEventType::AttackRolled, Guardian);
	if (TestNotNull(TEXT("The throw rolls an attack"), Throw) && State.FindUnit(Brute)->IsAlive())
	{
		const FSimStatusInstance* Taunt = State.FindUnit(Brute)->FindStatus(ESimStatus::Taunted);
		TestEqual(TEXT("Taunted by the Guardian on a hit only"), Taunt != nullptr && Taunt->SourceId == Guardian, Throw->bHit);
	}
	TestFalse(TEXT("No action slot used"), State.FindUnit(Guardian)->Budget.bPrimaryUsed || State.FindUnit(Guardian)->Budget.bBonusUsed);
	TestEqual(TEXT("No hand card used"), State.FindUnit(Guardian)->Hand.Num(), HandBefore);
	TestEqual(TEXT("Not counted as a card play"), PathTestFind(Events, ESimEventType::CardPlayed, Guardian) == nullptr, true);

	// Rogues have no Fury action.
	PathTestGiveTurn(State, Assassin, 2);
	TestFalse(TEXT("No Fury action for the Assassin"), SimCombat::ApplyCommand(State, Content, FSimCommand::MakeFuryAction(Assassin), Events, Error));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
