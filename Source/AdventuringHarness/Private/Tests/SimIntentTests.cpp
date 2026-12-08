// Adventuring - automation tests for monster decks, committed enemy intents and boss turns.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimCardDefs.h"
#include "SimCards.h"
#include "SimCombat.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimController.h"
#include "SimFightRunner.h"
#include "SimGrid.h"
#include "SimIntents.h"
#include "SimState.h"
#include "SimTypes.h"
#include "SimUnit.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	bool IntentTestLoadContent(FAutomationTestBase& Test, FSimContent& OutContent)
	{
		TArray<FString> Errors;
		const bool bLoaded = FSimContentLoader::LoadFromDirectory(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")), OutContent, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return bLoaded;
	}

	bool IntentTestMakeState(FAutomationTestBase& Test, const TArray<FString>& Rows, uint64 Seed, FSimState& OutState)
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

	int32 IntentTestPlace(FAutomationTestBase& Test, const FSimContent& Content, FSimState& State, const TCHAR* TemplateId,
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

	/** Mid-combat, round 1, with exactly one unit's turn open and a fresh budget for everyone. */
	void IntentTestGiveTurn(FSimState& State, int32 UnitId)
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

	void IntentTestSetIntent(FSimState& State, int32 UnitId, FName CardId, int32 TargetId)
	{
		FSimIntent Intent;
		Intent.UnitId = UnitId;
		Intent.CardId = CardId;
		Intent.TargetId = TargetId;
		Intent.Round = State.Round;
		State.Intents.Reset();
		State.Intents.Add(Intent);
	}

	int32 IntentTestCount(const TArray<FSimEvent>& Events, ESimEventType Type, int32 SourceId = INDEX_NONE)
	{
		int32 Count = 0;
		for (const FSimEvent& Event : Events)
		{
			Count += (Event.Type == Type && (SourceId == INDEX_NONE || Event.SourceId == SourceId)) ? 1 : 0;
		}
		return Count;
	}

	ESimIntentOutcome IntentTestOutcome(const FSimState& State, int32 UnitId)
	{
		const FSimIntent* Intent = State.FindIntent(UnitId);
		return Intent ? Intent->Outcome : ESimIntentOutcome::Pending;
	}

	const TCHAR* IntentTestOutcomeName(const FSimState& State, int32 UnitId)
	{
		return SimIntents::ToString(IntentTestOutcome(State, UnitId));
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimIntentMonsterDecksTest, "Adventuring.Sim.Intents.MonsterDecks", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimIntentMonsterDecksTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!IntentTestLoadContent(*this, Content))
	{
		return false;
	}

	// Doc: monster decks of 8 to 10 cards, and every card playable by its monster (gear and resource).
	const TCHAR* Monsters[] = { TEXT("goblin_skirmisher"), TEXT("bandit_cutthroat"), TEXT("bandit_archer"),
		TEXT("orc_brute"), TEXT("ogre"), TEXT("bandit_captain") };
	for (const TCHAR* MonsterId : Monsters)
	{
		const FSimUnitTemplate* Template = Content.FindUnit(FName(MonsterId));
		if (!TestNotNull(FString::Printf(TEXT("%s exists"), MonsterId), Template))
		{
			continue;
		}
		TestTrue(FString::Printf(TEXT("%s deck has 8-10 cards (has %d)"), MonsterId, Template->Deck.Num()),
			Template->Deck.Num() >= 8 && Template->Deck.Num() <= 10);

		FSimUnit Unit;
		TArray<FString> Errors;
		if (!FSimUnitFactory::Build(Content, *Template, 0, Unit, Errors))
		{
			AddError(FString::Printf(TEXT("%s failed to build"), MonsterId));
			continue;
		}
		Unit.ResourceCurrent = Unit.ResourceMax;
		Unit.Budget = FSimTurnBudget();

		FSimState State;
		for (const FName CardId : Template->Deck)
		{
			const FSimCardDef* Card = Content.FindCard(CardId);
			if (!Card || Card->Slot == ESimCardSlot::Reaction)
			{
				continue;
			}
			Unit.Hand = { CardId };
			FString Error;
			const bool bPlayable = SimCards::CanPlayNow(State, Content, Unit, *Card, Error);
			TestTrue(FString::Printf(TEXT("%s can play %s: %s"), MonsterId, *CardId.ToString(), *Error), bPlayable);
		}
	}

	// Fury monsters build Fury like warriors.
	FSimUnit Brute;
	TArray<FString> Errors;
	if (const FSimUnitTemplate* BruteTemplate = Content.FindUnit(TEXT("orc_brute")))
	{
		FSimUnitFactory::Build(Content, *BruteTemplate, 0, Brute, Errors);
		TestTrue(TEXT("Brute uses Fury"), Brute.Resource == FName(TEXT("Fury")));
		TestEqual(TEXT("Brute gains Fury on landing melee damage"), Brute.ResourceOnMeleeHit, 2);
		TestEqual(TEXT("Brute gains Fury when hurt"), Brute.ResourceOnDamaged, 1);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimIntentCommitTest, "Adventuring.Sim.Intents.Commit", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimIntentCommitTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!IntentTestLoadContent(*this, Content))
	{
		return false;
	}

	FSimState State;
	if (!IntentTestMakeState(*this, { TEXT("........"), TEXT("........"), TEXT("........") }, 3, State))
	{
		return false;
	}
	const int32 Guardian = IntentTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(1, 1));
	const int32 Brute = IntentTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(4, 1));
	const int32 Goblin = IntentTestPlace(*this, Content, State, TEXT("goblin_skirmisher"), ESimTeam::Enemy, FIntPoint(6, 2));
	if (Guardian == INDEX_NONE || Brute == INDEX_NONE || Goblin == INDEX_NONE)
	{
		return false;
	}

	TArray<FSimEvent> Events;
	SimCombat::StartCombat(State, Content, Events);
	TestEqual(TEXT("One intent per enemy"), State.Intents.Num(), 2);
	TestEqual(TEXT("IntentCommitted events"), IntentTestCount(Events, ESimEventType::IntentCommitted), 2);
	TestNull(TEXT("Heroes don't commit intents"), State.FindIntent(Guardian));
	if (const FSimIntent* Intent = State.FindIntent(Brute))
	{
		TestEqual(TEXT("Brute aims at the only hero"), Intent->TargetId, Guardian);
		TestEqual(TEXT("Committed this round"), Intent->Round, 1);
		TestTrue(TEXT("Pending until it acts"), Intent->IsPending());
		TestFalse(TEXT("Secret by default"), Intent->bRevealed);
		const FSimCardDef* Card = Intent->IsBasicAttack() ? nullptr : Content.FindCard(Intent->CardId);
		TestTrue(TEXT("The planned card is in hand and is an intent card"),
			Intent->IsBasicAttack() || (Card && SimIntents::IsIntentCard(*Card) && State.FindUnit(Brute)->Hand.Contains(Intent->CardId)));
	}
	else
	{
		AddError(TEXT("Brute committed no intent"));
	}

	// Committing plans uses no RNG: re-committing leaves both streams where they were.
	const uint64 CombatBefore = State.CombatRng.GetState();
	const uint64 CardsBefore = State.CardRng.GetState();
	TArray<FSimEvent> Recommit;
	SimIntents::CommitIntents(State, Content, Recommit);
	TestTrue(TEXT("Planning doesn't touch the RNG streams"), State.CombatRng.GetState() == CombatBefore && State.CardRng.GetState() == CardsBefore);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimIntentPlanTest, "Adventuring.Sim.Intents.Plan", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimIntentPlanTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!IntentTestLoadContent(*this, Content))
	{
		return false;
	}

	// Brute between two heroes; empty hand so only the basic attack is in play.
	FSimState State;
	if (!IntentTestMakeState(*this, { TEXT("..........."), TEXT("..........."), TEXT("...........") }, 5, State))
	{
		return false;
	}
	const int32 Guardian = IntentTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(2, 1));
	const int32 Assassin = IntentTestPlace(*this, Content, State, TEXT("assassin_rogue"), ESimTeam::Party, FIntPoint(4, 1));
	const int32 Brute = IntentTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(3, 1));
	if (Guardian == INDEX_NONE || Assassin == INDEX_NONE || Brute == INDEX_NONE)
	{
		return false;
	}
	State.Round = 1;
	FSimUnit& AssassinUnit = *State.FindUnit(Assassin);
	AssassinUnit.HP = AssassinUnit.Stats.MaxHP / 2; // bloodied, and less armored than the guardian

	FSimIntent Plan;
	TestTrue(TEXT("Plans something"), SimIntents::PlanIntent(State, Content, *State.FindUnit(Brute), Plan));
	TestTrue(TEXT("Basic attack (empty hand)"), Plan.IsBasicAttack());
	TestEqual(TEXT("Goes for the bloodied, softer assassin"), Plan.TargetId, Assassin);

	// Taunted: plans against the taunter.
	FSimStatusInstance Taunt;
	Taunt.Status = ESimStatus::Taunted;
	Taunt.Duration = 2;
	Taunt.SourceId = Guardian;
	State.FindUnit(Brute)->Statuses.Add(Taunt);
	SimIntents::PlanIntent(State, Content, *State.FindUnit(Brute), Plan);
	TestEqual(TEXT("Taunted: plans on the taunter"), Plan.TargetId, Guardian);
	State.FindUnit(Brute)->Statuses.Reset();

	// A heavy card in hand beats the basic attack (against a healthy hero: on the bloodied one either blow kills, and
	// with no hit roll the free basic attack does it as surely).
	State.FindUnit(Assassin)->HP = State.FindUnit(Assassin)->Stats.MaxHP;
	State.FindUnit(Brute)->Hand = { FName(TEXT("brutal_swing")) };
	SimIntents::PlanIntent(State, Content, *State.FindUnit(Brute), Plan);
	TestTrue(TEXT("Plans Brutal Swing"), Plan.CardId == FName(TEXT("brutal_swing")));

	// Nobody in reach: march on the nearest hero.
	FSimState Far;
	if (!IntentTestMakeState(*this, { TEXT("......................") }, 5, Far))
	{
		return false;
	}
	const int32 FarGuardian = IntentTestPlace(*this, Content, Far, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(0, 0));
	const int32 FarAssassin = IntentTestPlace(*this, Content, Far, TEXT("assassin_rogue"), ESimTeam::Party, FIntPoint(2, 0));
	const int32 FarBrute = IntentTestPlace(*this, Content, Far, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(21, 0));
	if (FarGuardian == INDEX_NONE || FarAssassin == INDEX_NONE || FarBrute == INDEX_NONE)
	{
		return false;
	}
	TestTrue(TEXT("Far: still plans"), SimIntents::PlanIntent(Far, Content, *Far.FindUnit(FarBrute), Plan));
	TestTrue(TEXT("Far: basic attack"), Plan.IsBasicAttack());
	TestEqual(TEXT("Far: the nearest hero"), Plan.TargetId, FarAssassin);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimIntentFollowTest, "Adventuring.Sim.Intents.Follow", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimIntentFollowTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!IntentTestLoadContent(*this, Content))
	{
		return false;
	}

	FSimState Start;
	if (!IntentTestMakeState(*this, { TEXT("..........."), TEXT("..........."), TEXT("...........") }, 9, Start))
	{
		return false;
	}
	const int32 Guardian = IntentTestPlace(*this, Content, Start, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(2, 1));
	const int32 Assassin = IntentTestPlace(*this, Content, Start, TEXT("assassin_rogue"), ESimTeam::Party, FIntPoint(4, 1));
	const int32 Brute = IntentTestPlace(*this, Content, Start, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(3, 1));
	if (Guardian == INDEX_NONE || Assassin == INDEX_NONE || Brute == INDEX_NONE)
	{
		return false;
	}
	IntentTestGiveTurn(Start, Brute);
	FSimBasicAI AI;
	FString Error;

	// Kept: the AI attacks the committed target even though the assassin is the "weakest" by its usual rule.
	{
		FSimState State = Start;
		State.FindUnit(Guardian)->HP = State.FindUnit(Guardian)->Stats.MaxHP;
		State.FindUnit(Assassin)->HP = 1;
		IntentTestSetIntent(State, Brute, NAME_None, Guardian);
		const FSimCommand Command = AI.ChooseCommand(State, Content, Brute);
		TestTrue(TEXT("Kept: attacks"), Command.Type == ESimCommandType::Attack);
		TestEqual(TEXT("Kept: the committed target"), Command.TargetId, Guardian);
		TArray<FSimEvent> Events;
		SimCombat::ApplyCommand(State, Content, Command, Events, Error);
		TestEqual(TEXT("Kept: outcome"), FString(IntentTestOutcomeName(State, Brute)), FString(TEXT("Kept")));
		TestEqual(TEXT("Kept: one IntentResolved"), IntentTestCount(Events, ESimEventType::IntentResolved, Brute), 1);
	}

	// Card intent from out of reach: walk first, then play it.
	{
		FSimState State = Start;
		State.FindUnit(Brute)->Position = FIntPoint(8, 1);
		State.FindUnit(Brute)->Hand = { FName(TEXT("brutal_swing")) };
		IntentTestSetIntent(State, Brute, TEXT("brutal_swing"), Assassin);
		const FSimCommand Walk = AI.ChooseCommand(State, Content, Brute);
		TestTrue(TEXT("Walk: moves first"), Walk.Type == ESimCommandType::Move);
		TArray<FSimEvent> Events;
		TestTrue(TEXT("Walk: legal"), SimCombat::ApplyCommand(State, Content, Walk, Events, Error));
		const FSimCommand Swing = AI.ChooseCommand(State, Content, Brute);
		TestTrue(TEXT("Walk: then plays the card"), Swing.Type == ESimCommandType::PlayCard && Swing.CardId == FName(TEXT("brutal_swing")));
		TestEqual(TEXT("Walk: at the committed target"), Swing.TargetId, Assassin);
	}

	// Retargeted: the committed target is down, the same basic attack goes elsewhere.
	{
		FSimState State = Start;
		IntentTestSetIntent(State, Brute, NAME_None, Assassin);
		State.FindUnit(Assassin)->HP = 0;
		const FSimCommand Command = AI.ChooseCommand(State, Content, Brute);
		TestTrue(TEXT("Retarget: still attacks"), Command.Type == ESimCommandType::Attack && Command.TargetId == Guardian);
		TArray<FSimEvent> Events;
		SimCombat::ApplyCommand(State, Content, Command, Events, Error);
		TestEqual(TEXT("Retarget: outcome"), FString(IntentTestOutcomeName(State, Brute)), FString(TEXT("Retargeted")));
	}

	// Fallback: a card intent, but the primary action went to the basic attack.
	{
		FSimState State = Start;
		State.FindUnit(Brute)->Hand = { FName(TEXT("brutal_swing")) };
		IntentTestSetIntent(State, Brute, TEXT("brutal_swing"), Guardian);
		TArray<FSimEvent> Events;
		SimCombat::ApplyCommand(State, Content, FSimCommand::MakeAttack(Brute, Guardian), Events, Error);
		TestEqual(TEXT("Fallback: outcome"), FString(IntentTestOutcomeName(State, Brute)), FString(TEXT("Fallback")));
	}

	// Abandoned: the turn ends with the intent unused.
	{
		FSimState State = Start;
		IntentTestSetIntent(State, Brute, NAME_None, Guardian);
		TArray<FSimEvent> Events;
		SimCombat::ApplyCommand(State, Content, FSimCommand::MakeEndTurn(Brute), Events, Error);
		TestEqual(TEXT("Abandoned: outcome"), FString(IntentTestOutcomeName(State, Brute)), FString(TEXT("Abandoned")));
	}

	// Ignoring intents (harness A/B): back to the usual weakest-target rule.
	{
		FSimState State = Start;
		State.FindUnit(Assassin)->HP = 1;
		IntentTestSetIntent(State, Brute, NAME_None, Guardian);
		FSimBasicAI Ignoring;
		Ignoring.bFollowIntents = false;
		const FSimCommand Command = Ignoring.ChooseCommand(State, Content, Brute);
		TestTrue(TEXT("Ignoring intents: weakest target"), Command.Type == ESimCommandType::Attack && Command.TargetId == Assassin);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimIntentBossTurnsTest, "Adventuring.Sim.Intents.BossTurns", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimIntentBossTurnsTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!IntentTestLoadContent(*this, Content))
	{
		return false;
	}

	// Far apart so turns are just EndTurn.
	FSimState State;
	if (!IntentTestMakeState(*this, { TEXT("......................") }, 13, State))
	{
		return false;
	}
	const int32 Guardian = IntentTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(0, 0));
	const int32 Captain = IntentTestPlace(*this, Content, State, TEXT("bandit_captain"), ESimTeam::Enemy, FIntPoint(21, 0));
	if (Guardian == INDEX_NONE || Captain == INDEX_NONE)
	{
		return false;
	}

	TArray<FSimEvent> Events;
	SimCombat::StartCombat(State, Content, Events);
	int32 CaptainEntries = 0;
	for (const int32 Id : State.InitiativeOrder)
	{
		CaptainEntries += Id == Captain ? 1 : 0;
	}
	TestEqual(TEXT("Boss appears twice in the order"), CaptainEntries, 2);
	TestEqual(TEXT("Hero appears once"), State.InitiativeOrder.Num(), 3);

	FString Error;
	for (int32 Guard = 0; Guard < 20 && State.Round < 2; ++Guard)
	{
		TArray<int32> Active;
		SimCombat::GetActiveUnits(State, Active);
		if (Active.Num() == 0)
		{
			break;
		}
		TestTrue(TEXT("EndTurn accepted"), SimCombat::ApplyCommand(State, Content, FSimCommand::MakeEndTurn(Active[0]), Events, Error));
	}

	int32 CaptainTurns = 0;
	int32 GuardianTurns = 0;
	int32 CaptainIntents = 0;
	for (const FSimEvent& Event : Events)
	{
		if (Event.Round != 1)
		{
			continue;
		}
		CaptainTurns += (Event.Type == ESimEventType::TurnStarted && Event.SourceId == Captain) ? 1 : 0;
		GuardianTurns += (Event.Type == ESimEventType::TurnStarted && Event.SourceId == Guardian) ? 1 : 0;
		CaptainIntents += (Event.Type == ESimEventType::IntentCommitted && Event.SourceId == Captain) ? 1 : 0;
	}
	TestEqual(TEXT("Boss takes two turns in round 1"), CaptainTurns, 2);
	TestEqual(TEXT("Hero takes one"), GuardianTurns, 1);
	TestEqual(TEXT("Boss plans again for its second turn"), CaptainIntents, 2);
	TestEqual(TEXT("Round 2 started"), State.Round, 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimIntentScenarioBatchTest, "Adventuring.Sim.Intents.ScenarioBatch", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimIntentScenarioBatchTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!IntentTestLoadContent(*this, Content))
	{
		return false;
	}

	// Every scenario with full monster decks plays to an end without the rules rejecting the AI.
	const TCHAR* Scenarios[] = { TEXT("bandit_ambush_l1"), TEXT("bandit_ambush_l5"), TEXT("bandit_ambush_l11"), TEXT("bandit_captain_l1"), TEXT("ogre_den_l1") };
	FSimBasicAI AI;
	FSimFightRunner::FOptions Options;
	Options.MaxRounds = 30;
	constexpr int32 Fights = 20;

	for (const TCHAR* ScenarioId : Scenarios)
	{
		int32 PartyWins = 0;
		int32 Rounds = 0;
		int32 Committed = 0;
		int32 Kept = 0;
		int32 Retargeted = 0;
		int32 Fallback = 0;
		int32 Abandoned = 0;
		for (int32 Seed = 1; Seed <= Fights; ++Seed)
		{
			FSimState State;
			TArray<FString> Errors;
			if (!FSimScenarioBuilder::Build(Content, FName(ScenarioId), static_cast<uint64>(Seed), State, Errors))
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
				AddError(FString::Printf(TEXT("%s seed %d timed out after %d rounds"), ScenarioId, Seed, Result.Rounds));
			}
			if (Result.RejectedCommands > 0)
			{
				AddError(FString::Printf(TEXT("%s seed %d: %d rejected AI commands, first: %s"), ScenarioId, Seed, Result.RejectedCommands, *Result.FirstRejection));
			}
			// Per-unit stats add up to the same damage the party took.
			int32 PartyTaken = 0;
			int32 EnemyDealt = 0;
			for (const FSimUnitFightStats& Stats : Result.UnitStats)
			{
				PartyTaken += Stats.Team == ESimTeam::Party ? Stats.DamageTaken : 0;
				EnemyDealt += Stats.Team == ESimTeam::Enemy ? Stats.DamageDealt : 0;
			}
			TestEqual(FString::Printf(TEXT("%s seed %d: one stats row per unit"), ScenarioId, Seed), Result.UnitStats.Num(), State.Units.Num());
			TestTrue(FString::Printf(TEXT("%s seed %d: enemy damage dealt can't exceed party damage taken"), ScenarioId, Seed), EnemyDealt <= PartyTaken);

			PartyWins += Result.Winner == ESimTeam::Party ? 1 : 0;
			Rounds += Result.Rounds;
			Committed += Result.IntentsCommitted;
			Kept += Result.IntentsKept;
			Retargeted += Result.IntentsRetargeted;
			Fallback += Result.IntentsFallback;
			Abandoned += Result.IntentsAbandoned;
		}
		TestTrue(FString::Printf(TEXT("%s: enemies commit intents"), ScenarioId), Committed > 0);
		TestTrue(FString::Printf(TEXT("%s: some intents are kept"), ScenarioId), Kept > 0);
		const double Resolved = FMath::Max(1, Kept + Retargeted + Fallback + Abandoned);
		AddInfo(FString::Printf(TEXT("%s: party won %d of %d, %.1f rounds; intents kept %.0f%%, retargeted %.0f%%, fallback %.0f%%, abandoned %.0f%%"),
			ScenarioId, PartyWins, Fights, static_cast<double>(Rounds) / Fights,
			100.0 * Kept / Resolved, 100.0 * Retargeted / Resolved, 100.0 * Fallback / Resolved, 100.0 * Abandoned / Resolved));
	}
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
