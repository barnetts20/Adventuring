// Adventuring - automation tests for reactions and the decision stack.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimCards.h"
#include "SimCombat.h"
#include "SimCombatMath.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimGeo.h"
#include "SimController.h"
#include "SimGrid.h"
#include "SimState.h"
#include "SimTypes.h"
#include "SimUnit.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	using FReactTestPolicy = TFunctionRef<int32(const FSimDecision&)>;

	bool ReactTestLoadContent(FAutomationTestBase& Test, FSimContent& OutContent)
	{
		TArray<FString> Errors;
		const bool bLoaded = FSimContentLoader::LoadFromDirectory(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")), OutContent, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return bLoaded;
	}

	bool ReactTestMakeState(FAutomationTestBase& Test, const TArray<FString>& Rows, uint64 Seed, FSimState& OutState)
	{
		FString Error;
		if (!FSimGrid::FromAscii(Rows, OutState.Grid, Error))
		{
			Test.AddError(Error);
			return false;
		}
		OutState.SeedRng(Seed);
		return true;
	}

	int32 ReactTestPlace(FAutomationTestBase& Test, const FSimContent& Content, FSimState& State, const TCHAR* TemplateId,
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
		Unit.ResourceCurrent = Unit.ResourceMax;
		FString PlaceError;
		const int32 Id = State.AddUnit(Unit, PlaceError);
		if (Id == INDEX_NONE)
		{
			Test.AddError(PlaceError);
		}
		return Id;
	}

	/** Mid-combat state with exactly one unit's turn open and a fresh budget for everyone. */
	void ReactTestGiveTurn(FSimState& State, int32 UnitId)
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

	/** Applies a command, answering every reaction window with Policy, like the fight runner does. */
	ESimApplyResult ReactTestApply(FSimState& State, const FSimContent& Content, FSimCommand Command, FReactTestPolicy Policy,
		TArray<FSimEvent>& Events, TArray<FSimDecision>* OutDecisions = nullptr, TArray<int32>* OutAnswers = nullptr)
	{
		FString Error;
		for (int32 Guard = 0; Guard < 32; ++Guard)
		{
			FSimDecision Decision;
			const ESimApplyResult Result = SimCombat::ApplyCommandEx(State, Content, Command, Events, Error, Decision);
			if (Result != ESimApplyResult::NeedsDecision)
			{
				if (OutAnswers)
				{
					*OutAnswers = Command.ReactionAnswers;
				}
				return Result;
			}
			if (OutDecisions)
			{
				OutDecisions->Add(Decision);
			}
			Command.ReactionAnswers.Add(Policy(Decision));
		}
		return ESimApplyResult::NeedsDecision;
	}

	int32 ReactTestPick(const FSimDecision& Decision, ESimReaction Reaction)
	{
		for (int32 Index = 0; Index < Decision.Options.Num(); ++Index)
		{
			if (Decision.Options[Index].Reaction == Reaction)
			{
				return Index;
			}
		}
		return INDEX_NONE;
	}

	const auto ReactTestPassAll = [](const FSimDecision&) -> int32 { return INDEX_NONE; };
	const auto ReactTestTakeAll = [](const FSimDecision&) -> int32 { return 0; };

	int32 ReactTestCount(const TArray<FSimEvent>& Events, ESimEventType Type, int32 SourceId = INDEX_NONE)
	{
		int32 Count = 0;
		for (const FSimEvent& Event : Events)
		{
			Count += (Event.Type == Type && (SourceId == INDEX_NONE || Event.SourceId == SourceId)) ? 1 : 0;
		}
		return Count;
	}

	const FSimEvent* ReactTestFind(const TArray<FSimEvent>& Events, ESimEventType Type, int32 SourceId = INDEX_NONE)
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

	const FSimEvent* ReactTestFindReaction(const TArray<FSimEvent>& Events, ESimReaction Reaction)
	{
		const FName Name(SimEnums::ToString(Reaction));
		for (const FSimEvent& Event : Events)
		{
			if (Event.Type == ESimEventType::ReactionUsed && Event.Name == Name)
			{
				return &Event;
			}
		}
		return nullptr;
	}

	/**
	 * Brute (attacker) adjacent to Defender; optionally a guardian next to both.
	 * Returns false if setup failed. The brute has the turn.
	 */
	struct FReactTestMelee
	{
		FSimState State;
		int32 Brute = INDEX_NONE;
		int32 Defender = INDEX_NONE;
		int32 Guardian = INDEX_NONE;
	};

	bool ReactTestBuildMelee(FAutomationTestBase& Test, const FSimContent& Content, uint64 Seed, const TCHAR* DefenderId,
		bool bWithGuardian, FReactTestMelee& Out)
	{
		Out = FReactTestMelee();
		if (!ReactTestMakeState(Test, { TEXT("......"), TEXT("......"), TEXT("......") }, Seed, Out.State))
		{
			return false;
		}
		Out.Defender = ReactTestPlace(Test, Content, Out.State, DefenderId, ESimTeam::Party, FIntPoint(2, 1));
		Out.Brute = ReactTestPlace(Test, Content, Out.State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(3, 1));
		if (bWithGuardian)
		{
			// Adjacent to both the defender and the brute, so a Protective Instinct counter is in reach.
			Out.Guardian = ReactTestPlace(Test, Content, Out.State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(2, 0));
		}
		if (Out.Defender == INDEX_NONE || Out.Brute == INDEX_NONE || (bWithGuardian && Out.Guardian == INDEX_NONE))
		{
			return false;
		}
		ReactTestGiveTurn(Out.State, Out.Brute);
		return true;
	}

	/** Finds a seed where the brute's basic attack on the defender hits when nobody reacts. */
	bool ReactTestFindHitSeed(FAutomationTestBase& Test, const FSimContent& Content, const TCHAR* DefenderId, bool bWithGuardian, uint64& OutSeed)
	{
		for (uint64 Seed = 1; Seed < 400; ++Seed)
		{
			FReactTestMelee Setup;
			if (!ReactTestBuildMelee(Test, Content, Seed, DefenderId, bWithGuardian, Setup))
			{
				return false;
			}
			TArray<FSimEvent> Events;
			ReactTestApply(Setup.State, Content, FSimCommand::MakeAttack(Setup.Brute, Setup.Defender), ReactTestPassAll, Events);
			const FSimEvent* Roll = ReactTestFind(Events, ESimEventType::AttackRolled, Setup.Brute);
			const FSimEvent* Damage = ReactTestFind(Events, ESimEventType::Damaged, Setup.Brute);
			if (Roll && Roll->bHit && !Roll->bCrit && Damage && Damage->Total >= 4)
			{
				OutSeed = Seed;
				return true;
			}
		}
		Test.AddError(TEXT("No seed found where the brute hits"));
		return false;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimReactionDecisionStackTest, "Adventuring.Sim.Reactions.DecisionStack", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimReactionDecisionStackTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ReactTestLoadContent(*this, Content))
	{
		return false;
	}

	FSimState Start;
	if (!ReactTestMakeState(*this, { TEXT("......"), TEXT("......"), TEXT("......"), TEXT("......") }, 7, Start))
	{
		return false;
	}
	const int32 Guardian = ReactTestPlace(*this, Content, Start, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(2, 2));
	const int32 Brute = ReactTestPlace(*this, Content, Start, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(3, 2));
	if (Guardian == INDEX_NONE || Brute == INDEX_NONE)
	{
		return false;
	}
	ReactTestGiveTurn(Start, Guardian);
	const FSimCommand StepAway = FSimCommand::MakeMove(Guardian, { FIntPoint(1, 2) });

	// An unanswered window stops the command and leaves everything as it was.
	{
		FSimState State = Start;
		TArray<FSimEvent> Events;
		FString Error;
		FSimDecision Decision;
		FSimState DecisionState;
		const ESimApplyResult Result = SimCombat::ApplyCommandEx(State, Content, StepAway, Events, Error, Decision, &DecisionState);
		TestTrue(TEXT("Leaving reach asks for a decision"), Result == ESimApplyResult::NeedsDecision);
		TestEqual(TEXT("The brute decides"), Decision.ReactorId, Brute);
		TestEqual(TEXT("Triggered by the guardian"), Decision.TriggerId, Guardian);
		TestTrue(TEXT("Leaving-reach window"), Decision.Window == ESimReactionWindow::LeavingReach);
		TestTrue(TEXT("One option: an opportunity attack"),
			Decision.Options.Num() == 1 && Decision.Options[0].Reaction == ESimReaction::OpportunityAttack);
		TestEqual(TEXT("No events while waiting"), Events.Num(), 0);
		TestTrue(TEXT("Guardian hasn't moved"), State.FindUnit(Guardian)->Position == FIntPoint(2, 2));
		TestEqual(TEXT("No movement spent"), State.FindUnit(Guardian)->Budget.MoveLeft, Start.FindUnit(Guardian)->Budget.MoveLeft);
		TestFalse(TEXT("Brute's reaction unspent"), State.FindUnit(Brute)->Budget.bReactionUsed);
		TestFalse(TEXT("State isn't left waiting"), State.bAwaitingDecision);
		// The window opens on the last short step still inside the brute's reach, partway to the next tile.
		const FSimUnit* AtWindow = DecisionState.FindUnit(Guardian);
		TestTrue(TEXT("Decision state shows the moment of the window"), AtWindow && AtWindow->Position == Decision.Pos
			&& SimGeo::Adjacent(*AtWindow, *DecisionState.FindUnit(Brute)) && AtWindow->Position.X < FSimPos(FIntPoint(2, 2)).X);
	}

	// Passing: the move happens with no attack.
	{
		FSimState State = Start;
		TArray<FSimEvent> Events;
		TestTrue(TEXT("Pass applies"), ReactTestApply(State, Content, StepAway, ReactTestPassAll, Events) == ESimApplyResult::Applied);
		TestEqual(TEXT("No opportunity attack"), ReactTestCount(Events, ESimEventType::OpportunityAttack), 0);
		TestTrue(TEXT("Guardian moved"), State.FindUnit(Guardian)->Position == FIntPoint(1, 2));
		TestFalse(TEXT("Brute kept its reaction"), State.FindUnit(Brute)->Budget.bReactionUsed);
	}

	// Taking it: one attack, reaction spent. The replay is deterministic.
	FSimState TakenA = Start;
	FSimState TakenB = Start;
	TArray<FSimEvent> EventsA;
	TArray<FSimEvent> EventsB;
	TArray<FSimDecision> Decisions;
	TArray<int32> Answers;
	TestTrue(TEXT("Take applies"), ReactTestApply(TakenA, Content, StepAway, ReactTestTakeAll, EventsA, &Decisions, &Answers) == ESimApplyResult::Applied);
	ReactTestApply(TakenB, Content, StepAway, ReactTestTakeAll, EventsB);
	TestEqual(TEXT("One opportunity attack"), ReactTestCount(EventsA, ESimEventType::OpportunityAttack), 1);
	TestTrue(TEXT("Brute spent its reaction"), TakenA.FindUnit(Brute)->Budget.bReactionUsed);
	TestTrue(TEXT("At least the one decision"), Decisions.Num() >= 1);
	TestEqual(TEXT("Same events"), EventsA.Num(), EventsB.Num());
	TestEqual(TEXT("Same HP"), TakenA.FindUnit(Guardian)->HP, TakenB.FindUnit(Guardian)->HP);

	// Submitting every answer up front resolves in one go, identically.
	FSimState Upfront = Start;
	FSimCommand Answered = StepAway;
	Answered.ReactionAnswers = Answers;
	TArray<FSimEvent> EventsC;
	FString Error;
	FSimDecision Unused;
	TestTrue(TEXT("Pre-answered command applies at once"),
		SimCombat::ApplyCommandEx(Upfront, Content, Answered, EventsC, Error, Unused) == ESimApplyResult::Applied);
	TestEqual(TEXT("Pre-answered: same events"), EventsC.Num(), EventsA.Num());
	TestEqual(TEXT("Pre-answered: same HP"), Upfront.FindUnit(Guardian)->HP, TakenA.FindUnit(Guardian)->HP);

	// The plain ApplyCommand still works, taking every reaction.
	FSimState Plain = Start;
	TArray<FSimEvent> EventsD;
	TestTrue(TEXT("ApplyCommand auto-answers"), SimCombat::ApplyCommand(Plain, Content, StepAway, EventsD, Error));
	TestEqual(TEXT("Auto-answer matches take-all"), EventsD.Num(), EventsA.Num());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimReactionDodgeTest, "Adventuring.Sim.Reactions.Dodge", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimReactionDodgeTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ReactTestLoadContent(*this, Content))
	{
		return false;
	}
	FReactTestMelee Setup;
	if (!ReactTestBuildMelee(*this, Content, 3, TEXT("assassin_rogue"), false, Setup))
	{
		return false;
	}
	// Collision combat: Dodge answers a blow that connected, rolling with it: proficiency + Agility + 1 off the hit.
	const FSimUnit* Rogue = Setup.State.FindUnit(Setup.Defender);
	const int32 Rolled = FMath::Max(1, Rogue->Stats.Proficiency + Rogue->Attributes.Modifier(ESimAttribute::Agility) + SimFormulas::DodgeFlatReduction);
	const FSimCommand Attack = FSimCommand::MakeAttack(Setup.Brute, Setup.Defender);

	FSimState Passed = Setup.State;
	TArray<FSimEvent> PassEvents;
	TArray<FSimDecision> Decisions;
	ReactTestApply(Passed, Content, Attack, ReactTestPassAll, PassEvents, &Decisions);
	TestTrue(TEXT("The rogue is asked when the blow lands"),
		Decisions.Num() >= 1 && Decisions[0].Window == ESimReactionWindow::AttackHit && Decisions[0].ReactorId == Setup.Defender
		&& ReactTestPick(Decisions[0], ESimReaction::Dodge) != INDEX_NONE);

	FSimState Dodged = Setup.State;
	TArray<FSimEvent> DodgeEvents;
	ReactTestApply(Dodged, Content, Attack, [](const FSimDecision& D) -> int32 { return ReactTestPick(D, ESimReaction::Dodge); }, DodgeEvents);
	const FSimEvent* Dodge = ReactTestFindReaction(DodgeEvents, ESimReaction::Dodge);
	TestTrue(TEXT("Dodge is reported with what it took off"), Dodge && Dodge->Value == Rolled);
	TestTrue(TEXT("Dodge spends the reaction"), Dodged.FindUnit(Setup.Defender)->Budget.bReactionUsed);
	const FSimEvent* PassRoll = ReactTestFind(PassEvents, ESimEventType::AttackRolled, Setup.Brute);
	const FSimEvent* DodgeRoll = ReactTestFind(DodgeEvents, ESimEventType::AttackRolled, Setup.Brute);
	TestTrue(TEXT("Same die either way"), PassRoll && DodgeRoll && PassRoll->Roll == DodgeRoll->Roll);
	const FSimEvent* PassDamage = ReactTestFind(PassEvents, ESimEventType::Damaged, Setup.Brute);
	const FSimEvent* DodgeDamage = ReactTestFind(DodgeEvents, ESimEventType::Damaged, Setup.Brute);
	TestTrue(TEXT("The dodged blow does less before Armor"), PassDamage && DodgeDamage
		&& DodgeDamage->Total == FMath::Max(0, PassDamage->Total - Rolled));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimReactionParryTest, "Adventuring.Sim.Reactions.Parry", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimReactionParryTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ReactTestLoadContent(*this, Content))
	{
		return false;
	}
	uint64 Seed = 0;
	if (!ReactTestFindHitSeed(*this, Content, TEXT("berserker_warrior"), false, Seed))
	{
		return false;
	}
	FReactTestMelee Setup;
	ReactTestBuildMelee(*this, Content, Seed, TEXT("berserker_warrior"), false, Setup);
	const FSimCommand Attack = FSimCommand::MakeAttack(Setup.Brute, Setup.Defender);

	FSimState Passed = Setup.State;
	TArray<FSimEvent> PassEvents;
	ReactTestApply(Passed, Content, Attack, ReactTestPassAll, PassEvents);

	FSimState Parried = Setup.State;
	TArray<FSimEvent> ParryEvents;
	TArray<FSimDecision> Decisions;
	ReactTestApply(Parried, Content, Attack, [](const FSimDecision& D) -> int32 { return ReactTestPick(D, ESimReaction::Parry); }, ParryEvents, &Decisions);

	TestTrue(TEXT("Parry is offered on a melee hit"), Decisions.Num() == 1 && Decisions[0].Window == ESimReactionWindow::AttackHit);
	const FSimEvent* Parry = ReactTestFindReaction(ParryEvents, ESimReaction::Parry);
	const FSimEvent* PassDamage = ReactTestFind(PassEvents, ESimEventType::Damaged, Setup.Brute);
	const FSimEvent* ParryDamage = ReactTestFind(ParryEvents, ESimEventType::Damaged, Setup.Brute);
	if (!TestNotNull(TEXT("Parry is reported"), Parry) || !PassDamage || !ParryDamage)
	{
		return false;
	}
	TestTrue(TEXT("Parry reduces by at least 1"), Parry->Value >= 1);
	TestEqual(TEXT("Damage reduced by the parry"), ParryDamage->Total, FMath::Max(0, PassDamage->Total - Parry->Value));
	TestTrue(TEXT("Parry spends the reaction"), Parried.FindUnit(Setup.Defender)->Budget.bReactionUsed);

	// Metrics: the stopped damage is credited to the parrying unit.
	const FSimEvent* Prevented = ReactTestFind(ParryEvents, ESimEventType::DamagePrevented, Setup.Defender);
	if (TestNotNull(TEXT("DamagePrevented is reported"), Prevented))
	{
		TestEqual(TEXT("Prevented = rolled - parried"), Prevented->Value, PassDamage->Total - ParryDamage->Total);
		TestFalse(TEXT("Parry doesn't take a blow for anyone"), Prevented->bHit);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimReactionProtectTest, "Adventuring.Sim.Reactions.ProtectiveInstinct", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimReactionProtectTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ReactTestLoadContent(*this, Content))
	{
		return false;
	}
	uint64 Seed = 0;
	if (!ReactTestFindHitSeed(*this, Content, TEXT("assassin_rogue"), true, Seed))
	{
		return false;
	}
	FReactTestMelee Setup;
	ReactTestBuildMelee(*this, Content, Seed, TEXT("assassin_rogue"), true, Setup);
	const int32 GuardianHP = Setup.State.FindUnit(Setup.Guardian)->HP;
	const int32 AssassinHP = Setup.State.FindUnit(Setup.Defender)->HP;

	FSimState State = Setup.State;
	TArray<FSimEvent> Events;
	TArray<FSimDecision> Decisions;
	ReactTestApply(State, Content, FSimCommand::MakeAttack(Setup.Brute, Setup.Defender),
		[](const FSimDecision& D) -> int32 { return ReactTestPick(D, ESimReaction::ProtectiveInstinct); }, Events, &Decisions);

	bool bGuardianAsked = false;
	for (const FSimDecision& Decision : Decisions)
	{
		bGuardianAsked |= Decision.ReactorId == Setup.Guardian && ReactTestPick(Decision, ESimReaction::ProtectiveInstinct) != INDEX_NONE;
	}
	TestTrue(TEXT("The adjacent guardian is offered Protective Instinct"), bGuardianAsked);

	const FSimEvent* Instinct = ReactTestFindReaction(Events, ESimReaction::ProtectiveInstinct);
	if (!TestNotNull(TEXT("Protective Instinct is reported"), Instinct))
	{
		return false;
	}
	const FSimEvent* Roll = ReactTestFind(Events, ESimEventType::AttackRolled, Setup.Brute);
	TestTrue(TEXT("Contested against the attack roll"), Roll && Instinct->Against == Roll->Roll);
	TestTrue(TEXT("Guardian spent its reaction"), State.FindUnit(Setup.Guardian)->Budget.bReactionUsed);

	if (Instinct->bHit)
	{
		TestEqual(TEXT("Won: the assassin is untouched"), State.FindUnit(Setup.Defender)->HP, AssassinHP);
		TestTrue(TEXT("Won: the guardian takes the blow"), State.FindUnit(Setup.Guardian)->HP <= GuardianHP);
		const FSimStatusInstance* Taunt = State.FindUnit(Setup.Brute)->FindStatus(ESimStatus::Taunted);
		TestTrue(TEXT("Won: the brute is Taunted by the guardian"), Taunt && Taunt->SourceId == Setup.Guardian);
		TestTrue(TEXT("Won: the guardian counters"), ReactTestCount(Events, ESimEventType::AttackRolled, Setup.Guardian) == 1);
	}
	else
	{
		TestTrue(TEXT("Lost: the assassin takes the hit"), State.FindUnit(Setup.Defender)->HP < AssassinHP);
		TestEqual(TEXT("Lost: the guardian is untouched"), State.FindUnit(Setup.Guardian)->HP, GuardianHP);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimReactionProtectRangedTest, "Adventuring.Sim.Reactions.ProtectiveInstinctRanged", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimReactionProtectRangedTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ReactTestLoadContent(*this, Content))
	{
		return false;
	}

	// An archer at (0,1) shoots the Magus at (7,1). Mode 0: the Guardian stands at (4,0), next to the line of fire.
	// Mode 1: it stands at (4,3), two tiles off the line, and isn't asked.
	for (int32 Mode = 0; Mode < 2; ++Mode)
	{
		bool bFound = false;
		for (uint64 Seed = 1; Seed < 400 && !bFound; ++Seed)
		{
			FSimState State;
			if (!ReactTestMakeState(*this, { TEXT("........"), TEXT("........"), TEXT("........"), TEXT("........") }, Seed, State))
			{
				return false;
			}
			const int32 Archer = ReactTestPlace(*this, Content, State, TEXT("bandit_archer"), ESimTeam::Enemy, FIntPoint(0, 1));
			const int32 Magus = ReactTestPlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(7, 1));
			const int32 Guardian = ReactTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, Mode == 0 ? FIntPoint(4, 0) : FIntPoint(4, 3));
			if (Archer == INDEX_NONE || Magus == INDEX_NONE || Guardian == INDEX_NONE)
			{
				return false;
			}
			State.FindUnit(Magus)->ResourceCurrent = 0; // no Shield
			ReactTestGiveTurn(State, Archer);

			TArray<FSimEvent> Events;
			TArray<FSimDecision> Decisions;
			ReactTestApply(State, Content, FSimCommand::MakeAttack(Archer, Magus),
				[](const FSimDecision& D) -> int32 { return ReactTestPick(D, ESimReaction::ProtectiveInstinct); }, Events, &Decisions);
			const FSimEvent* Roll = ReactTestFind(Events, ESimEventType::AttackRolled, Archer);
			if (!Roll || !Roll->bHit)
			{
				continue;
			}
			bFound = true;
			bool bAsked = false;
			for (const FSimDecision& Decision : Decisions)
			{
				bAsked |= Decision.ReactorId == Guardian && ReactTestPick(Decision, ESimReaction::ProtectiveInstinct) != INDEX_NONE;
			}
			if (Mode == 1)
			{
				TestFalse(TEXT("A Guardian away from the line of fire isn't asked"), bAsked);
				continue;
			}
			TestTrue(TEXT("The Guardian next to the line of fire is offered Protective Instinct"), bAsked);
			const FSimEvent* Instinct = ReactTestFindReaction(Events, ESimReaction::ProtectiveInstinct);
			if (TestNotNull(TEXT("Protective Instinct is reported"), Instinct) && Instinct->bHit)
			{
				const FSimEvent* Damage = ReactTestFind(Events, ESimEventType::Damaged, Archer);
				TestTrue(TEXT("Won: the Guardian takes the shot"), !Damage || Damage->TargetId == Guardian);
				const FSimStatusInstance* Taunt = State.FindUnit(Archer)->FindStatus(ESimStatus::Taunted);
				TestTrue(TEXT("Won: the archer is Taunted by the Guardian"), Taunt && Taunt->SourceId == Guardian);
			}
		}
		TestTrue(FString::Printf(TEXT("Found a seed where the archer hits (mode %d)"), Mode), bFound);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimReactionInterceptTest, "Adventuring.Sim.Reactions.Intercept", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimReactionInterceptTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ReactTestLoadContent(*this, Content))
	{
		return false;
	}
	uint64 Seed = 0;
	if (!ReactTestFindHitSeed(*this, Content, TEXT("assassin_rogue"), true, Seed))
	{
		return false;
	}
	FReactTestMelee Setup;
	ReactTestBuildMelee(*this, Content, Seed, TEXT("assassin_rogue"), true, Setup);
	const FName InterceptId(TEXT("intercept"));
	Setup.State.FindUnit(Setup.Guardian)->Hand = { InterceptId };
	const int32 AssassinHP = Setup.State.FindUnit(Setup.Defender)->HP;

	// Reaction cards can't be played as actions.
	{
		FSimState Turn = Setup.State;
		ReactTestGiveTurn(Turn, Setup.Guardian);
		FString Error;
		TArray<FSimEvent> Events;
		TestFalse(TEXT("Intercept can't be played on your turn"),
			SimCombat::ApplyCommand(Turn, Content, FSimCommand::MakePlayCard(Setup.Guardian, InterceptId, Setup.Defender), Events, Error));
	}

	FSimState State = Setup.State;
	TArray<FSimEvent> Events;
	ReactTestApply(State, Content, FSimCommand::MakeAttack(Setup.Brute, Setup.Defender),
		[](const FSimDecision& D) -> int32 { return ReactTestPick(D, ESimReaction::Intercept); }, Events);

	TestNotNull(TEXT("Intercept is reported"), ReactTestFindReaction(Events, ESimReaction::Intercept));
	const FSimEvent* Damage = ReactTestFind(Events, ESimEventType::Damaged, Setup.Brute);
	TestTrue(TEXT("The guardian takes the damage"), Damage && Damage->TargetId == Setup.Guardian);
	TestEqual(TEXT("The assassin is untouched"), State.FindUnit(Setup.Defender)->HP, AssassinHP);
	const FSimStatusInstance* Taunt = State.FindUnit(Setup.Brute)->FindStatus(ESimStatus::Taunted);
	TestTrue(TEXT("The brute is Taunted by the guardian for 2"), Taunt && Taunt->SourceId == Setup.Guardian && Taunt->Duration == 2);
	const FSimUnit& Guardian = *State.FindUnit(Setup.Guardian);
	TestFalse(TEXT("Card left the hand"), Guardian.Hand.Contains(InterceptId));
	TestTrue(TEXT("Card is discarded"), Guardian.DiscardPile.Contains(InterceptId));
	TestTrue(TEXT("Reaction spent"), Guardian.Budget.bReactionUsed);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimReactionOverwatchTest, "Adventuring.Sim.Reactions.Overwatch", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimReactionOverwatchTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ReactTestLoadContent(*this, Content))
	{
		return false;
	}
	FSimState Start;
	if (!ReactTestMakeState(*this, { TEXT("................") }, 5, Start))
	{
		return false;
	}
	const int32 Marksman = ReactTestPlace(*this, Content, Start, TEXT("marksman_rogue"), ESimTeam::Party, FIntPoint(0, 0));
	const int32 Brute = ReactTestPlace(*this, Content, Start, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(14, 0));
	if (Marksman == INDEX_NONE || Brute == INDEX_NONE)
	{
		return false;
	}
	const FName OverwatchId(TEXT("overwatch"));
	Start.FindUnit(Marksman)->Hand = { OverwatchId };
	const int32 Energy = Start.FindUnit(Marksman)->ResourceCurrent;
	ReactTestGiveTurn(Start, Brute);

	// Longbow range 12: (14,0) -> (13,0) stays out of range, (13,0) -> (12,0) enters it.
	const FSimCommand Approach = FSimCommand::MakeMove(Brute, { FIntPoint(13, 0), FIntPoint(12, 0), FIntPoint(11, 0) });

	FSimState Passed = Start;
	TArray<FSimEvent> PassEvents;
	TArray<FSimDecision> Decisions;
	ReactTestApply(Passed, Content, Approach, ReactTestPassAll, PassEvents, &Decisions);
	TestEqual(TEXT("Asked exactly once, on entering range"), Decisions.Num(), 1);
	// Asked at the first step that brings the mover into the bow's range (edge to edge), not before.
	const FSimUnit* Watcher = Start.FindUnit(Marksman);
	const FSimUnit* Walker = Start.FindUnit(Approach.ActorId);
	const double RangeNow = Decisions.Num() == 1 ? SimGeo::GapFrom(*Walker, Decisions[0].Pos, *Watcher) : -1.0;
	const double WeaponRange = SimCombatMath::GetAttackProfile(Content, *Watcher).Range;
	TestTrue(FString::Printf(TEXT("Entered-range window as it comes into range (gap %.2f m, range %.1f m)"), RangeNow, WeaponRange),
		Decisions.Num() == 1 && Decisions[0].Window == ESimReactionWindow::EnteredRange
		&& RangeNow <= WeaponRange + 1.e-6 && RangeNow > WeaponRange - 0.5 - 1.e-6);
	TestEqual(TEXT("Passing: no shot"), ReactTestCount(PassEvents, ESimEventType::AttackRolled), 0);
	TestTrue(TEXT("Passing: card kept"), Passed.FindUnit(Marksman)->Hand.Contains(OverwatchId));

	FSimState Fired = Start;
	TArray<FSimEvent> FireEvents;
	ReactTestApply(Fired, Content, Approach, ReactTestTakeAll, FireEvents);
	TestNotNull(TEXT("Overwatch is reported"), ReactTestFindReaction(FireEvents, ESimReaction::Overwatch));
	TestEqual(TEXT("The marksman shoots"), ReactTestCount(FireEvents, ESimEventType::AttackRolled, Marksman), 1);
	TestEqual(TEXT("Costs 1 Energy"), Fired.FindUnit(Marksman)->ResourceCurrent, Energy - 1);
	TestTrue(TEXT("Card is discarded"), Fired.FindUnit(Marksman)->DiscardPile.Contains(OverwatchId));
	const FSimUnit& BruteAfter = *Fired.FindUnit(Brute);
	TestTrue(TEXT("The brute keeps moving if it survives"), !BruteAfter.IsAlive() || BruteAfter.Position == FIntPoint(11, 0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimReactionAIPolicyTest, "Adventuring.Sim.Reactions.AIPolicy", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimReactionAIPolicyTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ReactTestLoadContent(*this, Content))
	{
		return false;
	}
	FReactTestMelee Setup;
	if (!ReactTestBuildMelee(*this, Content, 1, TEXT("assassin_rogue"), true, Setup))
	{
		return false;
	}
	FSimBasicAI AI;

	FSimDecision Decision;
	Decision.ReactorId = Setup.Guardian;
	Decision.TargetId = Setup.Defender;
	FSimReactionOption Intercept;
	Intercept.Reaction = ESimReaction::Intercept;
	FSimReactionOption Instinct;
	Instinct.Reaction = ESimReaction::ProtectiveInstinct;
	Decision.Options = { Intercept, Instinct };
	TestEqual(TEXT("Prefers Protective Instinct"), AI.ChooseReaction(Setup.State, Content, Decision), 1);

	Decision.Options = { Intercept };
	TestEqual(TEXT("Intercepts for a less armored ally"), AI.ChooseReaction(Setup.State, Content, Decision), 0);

	FSimReactionOption Attack;
	Attack.Reaction = ESimReaction::OpportunityAttack;
	Decision.Options = { Attack };
	TestEqual(TEXT("Takes opportunity attacks"), AI.ChooseReaction(Setup.State, Content, Decision), 0);

	Decision.Options.Reset();
	TestEqual(TEXT("Nothing to choose"), AI.ChooseReaction(Setup.State, Content, Decision), static_cast<int32>(INDEX_NONE));
	return true;
}

#endif
