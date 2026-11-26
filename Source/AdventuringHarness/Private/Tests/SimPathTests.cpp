// Adventuring - automation tests for class resources (Fury) and class paths.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimCardDefs.h"
#include "SimCards.h"
#include "SimCombat.h"
#include "SimContent.h"
#include "SimContentLoader.h"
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
			const FSimEvent* Damage = PathTestFind(Events, ESimEventType::Damaged, OutAttacker);
			if (Damage && Damage->Value > 0)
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
	State.Grid.Init(4, 1);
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
			State.Grid.Init(4, 3);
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
			State.Grid.Init(4, 3);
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
	for (int32 Mode = 0; Mode < 3; ++Mode)
	{
		auto Setup = [this, &Content, Mode](uint64 Seed, FSimState& State, int32& Attacker, int32& Target)
		{
			State.Grid.Init(5, 3);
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
			TestNull(TEXT("No opening, no bonus"), Triggered);
			TestFalse(TEXT("Bonus still available"), State.FindUnit(Attacker)->Budget.bPathBonusUsed);
		}
		else
		{
			TestTrue(FString::Printf(TEXT("Opening (mode %d) adds +1[W]"), Mode), Triggered && Triggered->Value == 1 && Triggered->Name == FName(TEXT("ExploitOpening")));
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
	for (int32 Mode = 0; Mode < 3; ++Mode)
	{
		auto Setup = [this, &Content, Mode](uint64 Seed, FSimState& State, int32& Attacker, int32& Target)
		{
			State.Grid.Init(8, 1);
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
			if (Mode == 2)
			{
				State.Grid.GetTile(FIntPoint(0, 0)).Elevation = 1;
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
			TestTrue(FString::Printf(TEXT("Steady Aim (mode %d) adds +1[W]"), Mode), Triggered && Triggered->Name == FName(TEXT("SteadyAim")));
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
	Start.Grid.Init(4, 3);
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

#endif
