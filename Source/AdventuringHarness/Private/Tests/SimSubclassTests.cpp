// Adventuring - automation tests for the third subclasses: Warlord (Battle Command), Trickster (Sleight), Oracle (Forewarn).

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
#include "SimIntents.h"
#include "SimPathfinding.h"
#include "SimState.h"
#include "SimTypes.h"
#include "SimUnit.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	bool ThirdTestLoadContent(FAutomationTestBase& Test, FSimContent& OutContent)
	{
		TArray<FString> Errors;
		const bool bLoaded = FSimContentLoader::LoadFromDirectory(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")), OutContent, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return bLoaded;
	}

	int32 ThirdTestPlace(FAutomationTestBase& Test, const FSimContent& Content, FSimState& State, const TCHAR* TemplateId,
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
		Unit.Stats.MaxHP = 500; // nobody drops mid-test
		Unit.HP = 500;
		FString PlaceError;
		const int32 Id = State.AddUnit(Unit, PlaceError);
		if (Id == INDEX_NONE)
		{
			Test.AddError(PlaceError);
		}
		return Id;
	}

	/** Mid-combat: UnitId's turn is open and everyone has a fresh budget. */
	void ThirdTestGiveTurn(FSimState& State, int32 UnitId)
	{
		State.bCombatStarted = true;
		State.bCombatOver = false;
		State.Round = 2;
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
			Unit.TurnsTaken = 2;
		}
	}

	int32 ThirdTestCount(const TArray<FSimEvent>& Events, ESimEventType Type, int32 SourceId = INDEX_NONE, FName Name = NAME_None)
	{
		int32 Count = 0;
		for (const FSimEvent& Event : Events)
		{
			if (Event.Type == Type && (SourceId == INDEX_NONE || Event.SourceId == SourceId) && (Name.IsNone() || Event.Name == Name))
			{
				++Count;
			}
		}
		return Count;
	}

	/** Applies Command, passing every reaction except those Answer picks (Answer returns an option index or INDEX_NONE). */
	template <typename AnswerType>
	bool ThirdTestApply(FSimState& State, const FSimContent& Content, FSimCommand Command, TArray<FSimEvent>& OutEvents, AnswerType&& Answer)
	{
		FString Error;
		for (int32 Guard = 0; Guard < 16; ++Guard)
		{
			FSimDecision Decision;
			const ESimApplyResult Result = SimCombat::ApplyCommandEx(State, Content, Command, OutEvents, Error, Decision);
			if (Result != ESimApplyResult::NeedsDecision)
			{
				return Result == ESimApplyResult::Applied;
			}
			Command.ReactionAnswers.Add(Answer(Decision));
		}
		return false;
	}

	bool ThirdTestApply(FSimState& State, const FSimContent& Content, const FSimCommand& Command, TArray<FSimEvent>& OutEvents)
	{
		return ThirdTestApply(State, Content, Command, OutEvents, [](const FSimDecision&) { return INDEX_NONE; });
	}

	/** A pending intent for an enemy, as CommitIntents would leave it. */
	void ThirdTestSetIntent(FSimState& State, int32 UnitId, FName CardId, int32 TargetId)
	{
		FSimIntent Intent;
		Intent.UnitId = UnitId;
		Intent.CardId = CardId;
		Intent.TargetId = TargetId;
		Intent.Round = State.Round;
		Intent.Value = 6.f;
		State.Intents.Add(Intent);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimThirdContentTest, "Adventuring.Sim.Subclasses.Content", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimThirdContentTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ThirdTestLoadContent(*this, Content))
	{
		return false;
	}
	FSimState State;
	State.Grid.Init(SimGeo::Tiles(3), SimGeo::Tiles(1));
	const int32 Warlord = ThirdTestPlace(*this, Content, State, TEXT("warlord_warrior"), ESimTeam::Party, FIntPoint(0, 0));
	const int32 Trickster = ThirdTestPlace(*this, Content, State, TEXT("trickster_rogue"), ESimTeam::Party, FIntPoint(1, 0));
	const int32 Oracle = ThirdTestPlace(*this, Content, State, TEXT("oracle_cleric"), ESimTeam::Party, FIntPoint(2, 0));
	if (Warlord == INDEX_NONE || Trickster == INDEX_NONE || Oracle == INDEX_NONE)
	{
		return false;
	}
	const FSimUnit& W = *State.FindUnit(Warlord);
	const FSimUnit& T = *State.FindUnit(Trickster);
	const FSimUnit& O = *State.FindUnit(Oracle);
	TestTrue(TEXT("Warlord path"), W.Path == ESimPath::BattleCommand);
	TestTrue(TEXT("Trickster path"), T.Path == ESimPath::Sleight);
	TestTrue(TEXT("Oracle path"), O.Path == ESimPath::Forewarn);
	TestTrue(TEXT("Warlords have a Fury action"), [&W]() { FString E; FSimUnit Full = W; Full.ResourceCurrent = SimFormulas::StandFastFuryCost; return SimCombat::CanUseFuryAction(Full, E); }());
	TestTrue(TEXT("Sleight grants Filch"), T.BasicActions.Contains(FName(SimFormulas::FilchCardId)));
	TestTrue(TEXT("Forewarn grants Augury"), O.BasicActions.Contains(FName(SimFormulas::AuguryCardId)));
	TestTrue(TEXT("Forewarn grants the Forewarn reaction"), O.HasReaction(ESimReaction::Forewarn));
	TestFalse(TEXT("Oracles trade the damage ward"), O.HasReaction(ESimReaction::ShieldOfFaith));
	TestTrue(TEXT("for Warding Prayer"), O.HasReaction(ESimReaction::WardingPrayer));
	TestTrue(TEXT("and Foretell"), O.BasicActions.Contains(FName(SimFormulas::ForetellCardId)));
	TestEqual(TEXT("Warlord deck"), W.Deck.Num(), SimFormulas::DeckSlots);
	TestTrue(TEXT("Warlord deck holds Coordinated Assault in slot 7"), W.Deck.IsValidIndex(6) && W.Deck[6] == FName(TEXT("coordinated_assault")));
	TestTrue(TEXT("Trickster deck holds Sabotage in slot 18"), T.Deck.IsValidIndex(17) && T.Deck[17] == FName(TEXT("sabotage")));
	TestTrue(TEXT("Oracle deck holds Prescient Ward in slot 9 (wards replace its damage swaps)"), O.Deck.IsValidIndex(8) && O.Deck[8] == FName(TEXT("prescient_ward")));
	TestTrue(TEXT("Warlord deck holds Bracing Blow in slot 24"), W.Deck.IsValidIndex(23) && W.Deck[23] == FName(TEXT("bracing_blow")));
	TestTrue(TEXT("Trickster deck holds Opening Strike in slot 25"), T.Deck.IsValidIndex(24) && T.Deck[24] == FName(TEXT("opening_strike")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimThirdBattleCommandTest, "Adventuring.Sim.Subclasses.BattleCommand", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimThirdBattleCommandTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ThirdTestLoadContent(*this, Content))
	{
		return false;
	}
	// Warlord and Assassin flank a brute. A Warlord hit sends the Assassin in, with its sneak dice, and the Assassin's
	// own once-a-turn bonus is left as it was.
	bool bCommanded = false;
	for (uint64 Seed = 1; Seed < 200 && !bCommanded; ++Seed)
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(3), SimGeo::Tiles(3));
		State.SeedRng(Seed);
		const int32 Warlord = ThirdTestPlace(*this, Content, State, TEXT("warlord_warrior"), ESimTeam::Party, FIntPoint(0, 1));
		const int32 Assassin = ThirdTestPlace(*this, Content, State, TEXT("assassin_rogue"), ESimTeam::Party, FIntPoint(2, 1));
		const int32 Brute = ThirdTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(1, 1));
		if (Warlord == INDEX_NONE || Assassin == INDEX_NONE || Brute == INDEX_NONE)
		{
			return false;
		}
		ThirdTestGiveTurn(State, Warlord);
		State.FindUnit(Assassin)->Budget.bPathBonusUsed = true; // it already used it on its own turn
		TArray<FSimEvent> Events;
		if (!ThirdTestApply(State, Content, FSimCommand::MakeAttack(Warlord, Brute), Events))
		{
			AddError(TEXT("Warlord attack rejected"));
			return false;
		}
		if (ThirdTestCount(Events, ESimEventType::PathTriggered, Warlord, FName(TEXT("BattleCommand"))) == 0)
		{
			TestEqual(TEXT("No command without a hit"), ThirdTestCount(Events, ESimEventType::AttackRolled, Assassin), 0);
			continue;
		}
		bCommanded = true;
		TestEqual(TEXT("The commanded Assassin swings once"), ThirdTestCount(Events, ESimEventType::AttackRolled, Assassin), 1);
		TestTrue(TEXT("The Assassin's own bonus is untouched"), State.FindUnit(Assassin)->Budget.bPathBonusUsed);
		TestTrue(TEXT("Once a turn"), State.FindUnit(Warlord)->Budget.bPathBonusUsed);
	}
	TestTrue(TEXT("Some seed lands the Warlord's hit"), bCommanded);

	// A Warlord is never commanded: two Warlords don't chain.
	{
		bool bHit = false;
		for (uint64 Seed = 1; Seed < 200 && !bHit; ++Seed)
		{
			FSimState State;
			State.Grid.Init(SimGeo::Tiles(3), SimGeo::Tiles(3));
			State.SeedRng(Seed);
			const int32 First = ThirdTestPlace(*this, Content, State, TEXT("warlord_warrior"), ESimTeam::Party, FIntPoint(0, 1));
			const int32 Second = ThirdTestPlace(*this, Content, State, TEXT("warlord_warrior"), ESimTeam::Party, FIntPoint(2, 1));
			const int32 Brute = ThirdTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(1, 1));
			ThirdTestGiveTurn(State, First);
			TArray<FSimEvent> Events;
			ThirdTestApply(State, Content, FSimCommand::MakeAttack(First, Brute), Events);
			for (const FSimEvent& Event : Events)
			{
				bHit |= Event.Type == ESimEventType::AttackRolled && Event.SourceId == First && Event.bHit;
			}
			TestEqual(TEXT("No Warlord is commanded"), ThirdTestCount(Events, ESimEventType::AttackRolled, Second), 0);
		}
	}

	// Read the Field: intents committed near a Warlord are revealed; far away they aren't.
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(12), SimGeo::Tiles(1));
		const int32 Warlord = ThirdTestPlace(*this, Content, State, TEXT("warlord_warrior"), ESimTeam::Party, FIntPoint(0, 0));
		const int32 Near = ThirdTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(2, 0));
		const int32 Far = ThirdTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(11, 0));
		ThirdTestGiveTurn(State, Warlord);
		TArray<FSimEvent> Events;
		SimIntents::CommitIntents(State, Content, Events);
		const FSimIntent* NearIntent = State.FindIntent(Near);
		const FSimIntent* FarIntent = State.FindIntent(Far);
		TestTrue(TEXT("Near intent revealed"), NearIntent && NearIntent->bRevealed);
		TestTrue(TEXT("Far intent hidden"), FarIntent && !FarIntent->bRevealed);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimThirdStandFastTest, "Adventuring.Sim.Subclasses.StandFast", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimThirdStandFastTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ThirdTestLoadContent(*this, Content))
	{
		return false;
	}
	// Stand Fast (replaced Press the Attack): the Warlord covers an ally; the enemy next to it is Taunted toward the
	// Warlord (within 3 tiles), and the first attack that hits the ally hits the Warlord instead.
	bool bRedirected = false;
	for (uint64 Seed = 1; Seed < 200 && !bRedirected; ++Seed)
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(5), SimGeo::Tiles(3));
		State.SeedRng(Seed);
		const int32 Warlord = ThirdTestPlace(*this, Content, State, TEXT("warlord_warrior"), ESimTeam::Party, FIntPoint(0, 0));
		const int32 Evoker = ThirdTestPlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(1, 1));
		const int32 Brute = ThirdTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(2, 1));
		ThirdTestGiveTurn(State, Warlord);
		State.FindUnit(Warlord)->ResourceCurrent = SimFormulas::StandFastFuryCost;
		TArray<FSimEvent> Events;
		if (!ThirdTestApply(State, Content, FSimCommand::MakeFuryAction(Warlord, Evoker), Events))
		{
			AddError(TEXT("Stand Fast rejected"));
			return false;
		}
		TestEqual(TEXT("Fury spent"), State.FindUnit(Warlord)->ResourceCurrent, 0);
		TestTrue(TEXT("Ally Covered"), State.FindUnit(Evoker)->HasStatus(ESimStatus::Covered));
		TestEqual(TEXT("Fury action event"), ThirdTestCount(Events, ESimEventType::FuryAction, Warlord, FName(TEXT("StandFast"))), 1);
		const FSimStatusInstance* Taunt = State.FindUnit(Brute)->FindStatus(ESimStatus::Taunted);
		TestTrue(TEXT("The adjacent enemy is Taunted toward the Warlord"), Taunt && Taunt->SourceId == Warlord);

		// The brute swings at the covered Evoker anyway (a test command; the taunt only binds when it can reach the Warlord).
		ThirdTestGiveTurn(State, Brute);
		State.FindUnit(Brute)->Statuses.Reset();
		const int32 WarlordHP = State.FindUnit(Warlord)->HP;
		const int32 EvokerHP = State.FindUnit(Evoker)->HP;
		Events.Reset();
		ThirdTestApply(State, Content, FSimCommand::MakeAttack(Brute, Evoker), Events);
		bool bHit = false;
		for (const FSimEvent& Event : Events)
		{
			bHit |= Event.Type == ESimEventType::AttackRolled && Event.SourceId == Brute && Event.bHit;
		}
		if (!bHit)
		{
			continue;
		}
		bRedirected = true;
		TestEqual(TEXT("The Evoker takes nothing"), State.FindUnit(Evoker)->HP, EvokerHP);
		TestTrue(TEXT("The Warlord takes the hit"), State.FindUnit(Warlord)->HP < WarlordHP || ThirdTestCount(Events, ESimEventType::Damaged, Brute) > 0);
		TestFalse(TEXT("Cover is spent by one hit"), State.FindUnit(Evoker)->HasStatus(ESimStatus::Covered));
		TestEqual(TEXT("StandFast triggered"), ThirdTestCount(Events, ESimEventType::PathTriggered, Warlord, FName(TEXT("StandFast"))), 1);
	}
	TestTrue(TEXT("Some seed lands the hit on the covered ally"), bRedirected);

	// Stand Fast needs an ally, not an enemy.
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(3), SimGeo::Tiles(1));
		const int32 Warlord = ThirdTestPlace(*this, Content, State, TEXT("warlord_warrior"), ESimTeam::Party, FIntPoint(0, 0));
		const int32 Brute = ThirdTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(1, 0));
		ThirdTestGiveTurn(State, Warlord);
		State.FindUnit(Warlord)->ResourceCurrent = SimFormulas::StandFastFuryCost;
		TArray<FSimEvent> Events;
		TestFalse(TEXT("Can't cover an enemy"), ThirdTestApply(State, Content, FSimCommand::MakeFuryAction(Warlord, Brute), Events));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimThirdSleightTest, "Adventuring.Sim.Subclasses.Sleight", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimThirdSleightTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ThirdTestLoadContent(*this, Content))
	{
		return false;
	}
	// A hit on an enemy planning a card locks that card until the end of its next turn.
	for (const bool bCardIntent : { true, false })
	{
		bool bBroken = false;
		for (uint64 Seed = 1; Seed < 200 && !bBroken; ++Seed)
		{
			FSimState State;
			State.Grid.Init(SimGeo::Tiles(3), SimGeo::Tiles(1));
			State.SeedRng(Seed);
			const int32 Trickster = ThirdTestPlace(*this, Content, State, TEXT("trickster_rogue"), ESimTeam::Party, FIntPoint(0, 0));
			const int32 Brute = ThirdTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(1, 0));
			ThirdTestGiveTurn(State, Trickster);
			const FName Planned(TEXT("brutal_swing"));
			FSimUnit* B = State.FindUnit(Brute);
			B->Hand.Reset();
			B->Hand.Add(Planned);
			ThirdTestSetIntent(State, Brute, bCardIntent ? Planned : NAME_None, Trickster);
			TArray<FSimEvent> Events;
			ThirdTestApply(State, Content, FSimCommand::MakeAttack(Trickster, Brute), Events);
			if (ThirdTestCount(Events, ESimEventType::PathTriggered, Trickster, FName(TEXT("Sleight"))) == 0)
			{
				continue;
			}
			bBroken = true;
			const FSimIntent* Intent = State.FindIntent(Brute);
			TestTrue(TEXT("The intent is broken"), Intent && Intent->bBroken && Intent->Outcome == ESimIntentOutcome::Abandoned);
			B = State.FindUnit(Brute);
			TestTrue(TEXT("A broken plan always leaves it Dazzled"), B->HasStatus(ESimStatus::Dazzled));
			if (bCardIntent)
			{
				TestEqual(TEXT("The planned card is locked"), B->LockedCardId, Planned);
				ThirdTestGiveTurn(State, Brute);
				B = State.FindUnit(Brute);
				B->ResourceCurrent = B->ResourceMax;
				FString Error;
				const FSimCardDef* Card = Content.FindCard(Planned);
				TestFalse(TEXT("Locked card can't be played"), Card && SimCards::CanPlayNow(State, Content, *B, *Card, Error));
				TArray<FSimEvent> EndEvents;
				ThirdTestApply(State, Content, FSimCommand::MakeEndTurn(Brute), EndEvents);
				TestEqual(TEXT("The lock lasts the round, past its turn"), State.FindUnit(Brute)->LockedCardId, Planned);
			}

		}
		TestTrue(bCardIntent ? TEXT("Some seed breaks a card intent") : TEXT("Some seed breaks a basic intent"), bBroken);
	}

	// Filch: steal a card from an adjacent hand; it costs nothing and leaves the fight once played.
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(3), SimGeo::Tiles(1));
		State.SeedRng(5);
		const int32 Trickster = ThirdTestPlace(*this, Content, State, TEXT("trickster_rogue"), ESimTeam::Party, FIntPoint(0, 0));
		const int32 Brute = ThirdTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(1, 0));
		ThirdTestGiveTurn(State, Trickster);
		const FName Loot(TEXT("second_wind"));
		State.FindUnit(Brute)->Hand.Reset();
		State.FindUnit(Brute)->Hand.Add(Loot);
		ThirdTestSetIntent(State, Brute, Loot, Brute);
		FSimUnit* T = State.FindUnit(Trickster);
		T->Hand.Reset();
		const int32 EnergyBefore = T->ResourceCurrent;
		TArray<FSimEvent> Events;
		TestTrue(TEXT("Filch applies"), ThirdTestApply(State, Content, FSimCommand::MakeBasicAction(Trickster, FName(SimFormulas::FilchCardId), Brute), Events));
		T = State.FindUnit(Trickster);
		TestTrue(TEXT("The card is in the Trickster's hand"), T->Hand.Contains(Loot));
		TestTrue(TEXT("...marked stolen"), T->StolenCards.Contains(Loot));
		TestFalse(TEXT("...and gone from the brute's"), State.FindUnit(Brute)->Hand.Contains(Loot));
		TestTrue(TEXT("Taking its planned card breaks the plan"), State.FindIntent(Brute)->bBroken);
		TestEqual(TEXT("Filch costs 1 Energy"), T->ResourceCurrent, EnergyBefore - 1);
		TestEqual(TEXT("Filch counts as a steal this fight"), T->StealsThisFight, 1);
		const FSimCardDef* Card = Content.FindCard(Loot);
		const int32 EnergyBeforePlay = T->ResourceCurrent;
		Events.Reset();
		const FSimCommand Play = FSimCommand::MakePlayCard(Trickster, Loot, Card && Card->Target == ESimCardTarget::Self ? Trickster : Trickster);
		TestTrue(TEXT("A stolen card plays though it costs another resource"), ThirdTestApply(State, Content, Play, Events));
		T = State.FindUnit(Trickster);
		TestEqual(TEXT("...for free"), T->ResourceCurrent, FMath::Min(T->ResourceMax, EnergyBeforePlay));
		TestFalse(TEXT("...and it leaves the fight"), T->DiscardPile.Contains(Loot) || T->Hand.Contains(Loot) || T->StolenCards.Contains(Loot));
		TestEqual(TEXT("A played steal still counts"), T->StealsThisFight, 1);
	}

	// Rob Blind: 1d6 more per steal this fight, capped at RobBlindStealCap.
	{
		const FName RobBlind(TEXT("rob_blind"));
		TestNotNull(TEXT("Rob Blind exists"), Content.FindCard(RobBlind));
		auto TotalDamage = [&](int32 Steals)
		{
			int32 Total = 0;
			for (int32 Seed = 1; Seed <= 200; ++Seed)
			{
				FSimState State;
				State.Grid.Init(SimGeo::Tiles(3), SimGeo::Tiles(1));
				State.SeedRng(Seed);
				const int32 Trickster = ThirdTestPlace(*this, Content, State, TEXT("trickster_rogue"), ESimTeam::Party, FIntPoint(0, 0));
				const int32 Brute = ThirdTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(1, 0));
				ThirdTestGiveTurn(State, Trickster);
				FSimUnit* T = State.FindUnit(Trickster);
				T->Path = ESimPath::None; // no Sleight dice, so only the card's dice differ
				T->Hand.Reset();
				T->Hand.Add(RobBlind);
				T->ResourceCurrent = T->ResourceMax;
				T->StealsThisFight = Steals;
				FSimUnit* B = State.FindUnit(Brute);
				B->Stats.MaxHP = 10000;
				B->HP = 10000;
				TArray<FSimEvent> Events;
				ThirdTestApply(State, Content, FSimCommand::MakePlayCard(Trickster, RobBlind, Brute), Events);
				Total += 10000 - State.FindUnit(Brute)->HP;
			}
			return Total;
		};
		const int32 None = TotalDamage(0);
		const int32 Three = TotalDamage(3);
		const int32 Five = TotalDamage(5);
		TestTrue(TEXT("Steals add Rob Blind damage"), Three > None + 200);
		TestEqual(TEXT("...capped at three steals"), Five, Three);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimThirdForewarnTest, "Adventuring.Sim.Subclasses.Forewarn", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimThirdForewarnTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ThirdTestLoadContent(*this, Content))
	{
		return false;
	}
	// Extra makings of the blow by the Oracle's level (Sam, 2026-12-01): 1 at 1-5, 2 at 6-10, 3 from 11.
	TestEqual(TEXT("Level 1: one more"), SimFormulas::ForewarnExtraRolls(1), 1);
	TestEqual(TEXT("Level 5: one more"), SimFormulas::ForewarnExtraRolls(5), 1);
	TestEqual(TEXT("Level 6: two more"), SimFormulas::ForewarnExtraRolls(6), 2);
	TestEqual(TEXT("Level 10: two more"), SimFormulas::ForewarnExtraRolls(10), 2);
	TestEqual(TEXT("Level 11: three more"), SimFormulas::ForewarnExtraRolls(11), 3);

	// Forewarn redesign (2026-12-03): the Oracle spends its lowest omen before an enemy's blow at its side and the blow's
	// aim is pushed off (a swing as if the ally sidestepped 1 m, a shot veers). Over many seeds the brute's blows at its
	// ally hurt less; its own side's blows are never offered.
	for (const bool bSaveAlly : { true, false })
	{
		int64 HurtPlain = 0;
		int64 HurtWarned = 0;
		for (int32 Seed = 1; Seed <= 150; ++Seed)
		{
			for (const bool bWarn : { false, true })
			{
				FSimState State;
				State.Grid.Init(SimGeo::Tiles(4), SimGeo::Tiles(1));
				State.SeedRng(Seed);
				const int32 Oracle = ThirdTestPlace(*this, Content, State, TEXT("oracle_cleric"), ESimTeam::Party, FIntPoint(0, 0));
				const int32 Guardian = ThirdTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(1, 0));
				const int32 Brute = ThirdTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(2, 0));
				const int32 Attacker = bSaveAlly ? Brute : Guardian;
				ThirdTestGiveTurn(State, Attacker);
				FSimUnit* O = State.FindUnit(Oracle);
				O->Level = 11;
				O->Omens = { 40, 7, 90 };
				auto SideHealth = [&State](ESimTeam Team)
				{
					int64 Sum = 0;
					for (const FSimUnit& Unit : State.Units)
					{
						Sum += Unit.Team == Team ? Unit.HP : 0;
					}
					return Sum;
				};
				const ESimTeam Hurt = bSaveAlly ? ESimTeam::Party : ESimTeam::Enemy;
				const int64 Before = SideHealth(Hurt);
				bool bOffered = false;
				int32 OfferedOmen = 0;
				TArray<FSimEvent> Events;
				ThirdTestApply(State, Content, FSimCommand::MakeAttack(Attacker, bSaveAlly ? Guardian : Brute), Events, [&](const FSimDecision& Decision) -> int32
				{
					if (Decision.Window != ESimReactionWindow::AttackRolled || Decision.ReactorId != Oracle)
					{
						return INDEX_NONE;
					}
					bOffered = Decision.Options.Num() == 1 && Decision.Options[0].Reaction == ESimReaction::Forewarn;
					OfferedOmen = bOffered ? Decision.Options[0].Value : 0;
					return bWarn ? 0 : INDEX_NONE;
				});
				const int64 Loss = Before - SideHealth(Hurt);
				(bWarn ? HurtWarned : HurtPlain) += Loss;
				if (!bSaveAlly)
				{
					TestFalse(TEXT("Not offered on its own side's blows"), bOffered);
				}
				else if (Seed == 1)
				{
					TestTrue(TEXT("Forewarn is offered before the blow"), bOffered);
					TestEqual(TEXT("...with the lowest omen"), OfferedOmen, 7);
					if (bWarn)
					{
						const FSimUnit* After = State.FindUnit(Oracle);
						TestTrue(TEXT("The omen is spent"), After && !After->Omens.Contains(7) && After->Omens.Num() == 2);
						TestTrue(TEXT("Forewarn costs the Oracle's reaction"), After && After->Budget.bReactionUsed);
						const FSimEvent* Used = Events.FindByPredicate([](const FSimEvent& E) { return E.Type == ESimEventType::ReactionUsed && E.Name == FName(SimEnums::ToString(ESimReaction::Forewarn)); });
						TestTrue(TEXT("The reaction names the omen"), Used && Used->Value == 7);
						const int32 Traces = Events.FilterByPredicate([Attacker](const FSimEvent& E) { return E.Type == ESimEventType::Traced && E.SourceId == Attacker; }).Num();
						TestEqual(TEXT("One swing is drawn"), Traces, 1);
					}
				}
			}
		}
		AddInfo(FString::Printf(TEXT("Forewarn %s: %lld plain, %lld warned"), bSaveAlly ? TEXT("on the brute's blows") : TEXT("on the ally's blows"), HurtPlain, HurtWarned));
		if (bSaveAlly)
		{
			TestTrue(TEXT("Warned, the brute's blows hurt the Oracle's side less"), HurtWarned < HurtPlain * 3 / 4);
		}
		else
		{
			TestEqual(TEXT("Its own side's blows are untouched"), HurtWarned, HurtPlain);
		}
	}

	// Omens: rolled each round, Augury adds one, at most OmenMax.
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(3), SimGeo::Tiles(1));
		State.SeedRng(3);
		const int32 Oracle = ThirdTestPlace(*this, Content, State, TEXT("oracle_cleric"), ESimTeam::Party, FIntPoint(0, 0));
		ThirdTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(2, 0));
		TArray<FSimEvent> Events;
		SimCombat::StartCombat(State, Content, Events);
		TestEqual(TEXT("Round 1 omens"), State.FindUnit(Oracle)->Omens.Num(), SimFormulas::ForewarnOmens);
		ThirdTestGiveTurn(State, Oracle);
		FSimUnit* O = State.FindUnit(Oracle);
		O->ResourceCurrent = O->ResourceMax;
		O->Omens = { 5, 6 };
		Events.Reset();
		TestTrue(TEXT("Augury applies"), ThirdTestApply(State, Content, FSimCommand::MakeBasicAction(Oracle, FName(SimFormulas::AuguryCardId), Oracle), Events));
		TestEqual(TEXT("Augury banks an omen"), State.FindUnit(Oracle)->Omens.Num(), 3);
		State.FindUnit(Oracle)->Budget.bQuickUsed = false;
		ThirdTestApply(State, Content, FSimCommand::MakeBasicAction(Oracle, FName(SimFormulas::AuguryCardId), Oracle), Events);
		TestEqual(TEXT("No more than OmenMax"), State.FindUnit(Oracle)->Omens.Num(), SimFormulas::OmenMax);
	}

	// Twist of Fate takes the best omen when it beats the roll; SixthSense makes the next attack roll twice.
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(4), SimGeo::Tiles(1));
		State.SeedRng(4);
		const int32 Oracle = ThirdTestPlace(*this, Content, State, TEXT("oracle_cleric"), ESimTeam::Party, FIntPoint(0, 0));
		const int32 Brute = ThirdTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(3, 0));
		State.FindUnit(Brute)->Stats.Evasion = SimFormulas::JinkFloorEvasion; // no jink: every blow connects
		ThirdTestGiveTurn(State, Oracle);
		FSimUnit* O = State.FindUnit(Oracle);
		O->ResourceCurrent = O->ResourceMax;
		O->Omens = { 95 };
		O->Hand.Reset();
		O->Hand.Add(FName(TEXT("twist_of_fate")));
		TArray<FSimEvent> Events;
		TestTrue(TEXT("Twist of Fate plays"), ThirdTestApply(State, Content, FSimCommand::MakePlayCard(Oracle, FName(TEXT("twist_of_fate")), Brute), Events));
		// Twist of Fate no longer reads omens (class pool rule, 2026-12-02): it works for any Cleric and Blinds on a hit.
		const FSimEvent* Roll = Events.FindByPredicate([Oracle](const FSimEvent& E) { return E.Type == ESimEventType::AttackRolled && E.SourceId == Oracle; });
		TestTrue(TEXT("Twist of Fate rolls"), Roll != nullptr);
		TestEqual(TEXT("The omen is left banked"), State.FindUnit(Oracle)->Omens.Num(), 1);

		State.FindUnit(Brute)->Statuses.Add({ ESimStatus::SixthSense, 2, Oracle, 0, false });
		ThirdTestGiveTurn(State, Oracle);
		State.FindUnit(Oracle)->Omens.Reset();
		Events.Reset();
		State.FindUnit(Oracle)->Hand.Add(FName(TEXT("twist_of_fate")));
		State.FindUnit(Oracle)->ResourceCurrent = State.FindUnit(Oracle)->ResourceMax;
		ThirdTestApply(State, Content, FSimCommand::MakePlayCard(Oracle, FName(TEXT("twist_of_fate")), Brute), Events);
		TestFalse(TEXT("SixthSense is spent by one attack"), State.FindUnit(Brute)->HasStatus(ESimStatus::SixthSense));
	}
	return true;
}

#endif

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimThirdDecoyTest, "Adventuring.Sim.Subclasses.DecoyDouble", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimThirdDecoyTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ThirdTestLoadContent(*this, Content))
	{
		return false;
	}
	const FName Decoy(TEXT("decoy_double"));
	const FSimCardDef* Card = Content.FindCard(Decoy);
	if (!TestNotNull(TEXT("Decoy Double exists"), Card))
	{
		return false;
	}

	FSimState State;
	State.Grid.Init(SimGeo::Tiles(9), SimGeo::Tiles(3));
	State.SeedRng(3);
	const int32 Trickster = ThirdTestPlace(*this, Content, State, TEXT("trickster_rogue"), ESimTeam::Party, FIntPoint(2, 1));
	const int32 Mender = ThirdTestPlace(*this, Content, State, TEXT("mender_cleric"), ESimTeam::Party, FIntPoint(0, 1));
	const int32 Brute = ThirdTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(4, 1));
	const int32 Captain = ThirdTestPlace(*this, Content, State, TEXT("bandit_captain"), ESimTeam::Enemy, FIntPoint(5, 1));
	const int32 FarAway = ThirdTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(8, 2));
	if (Captain == INDEX_NONE)
	{
		return false;
	}
	State.FindUnit(Captain)->Tier = ESimTier::Boss;
	ThirdTestGiveTurn(State, Trickster);
	FSimUnit* T = State.FindUnit(Trickster);
	T->Hand.Reset();
	T->Hand.Add(Decoy);
	T->ResourceCurrent = T->ResourceMax;
	const int32 PartyBefore = State.CountLiving(ESimTeam::Party);

	TArray<FSimEvent> Events;
	TestTrue(TEXT("Decoy Double plays"), ThirdTestApply(State, Content, FSimCommand::MakePlayCard(Trickster, Decoy, Trickster), Events));
	const FSimUnit* Double = State.Units.FindByPredicate([](const FSimUnit& Unit) { return Unit.bIllusion && Unit.IsAlive(); });
	if (!TestNotNull(TEXT("A double appears"), Double))
	{
		return false;
	}
	const int32 DoubleId = Double->Id;
	T = State.FindUnit(Trickster);
	TestEqual(TEXT("It has 5 HP"), Double->HP, 5);
	TestEqual(TEXT("...the Trickster's Evasion +2"), Double->GetEvasion(), T->Stats.Evasion + SimFormulas::IllusionEvasionBonus);
	TestTrue(TEXT("...next to the Trickster"), SimGeo::Adjacent(*Double, *T));
	TestTrue(TEXT("...with nothing to play or react with"), Double->Hand.Num() == 0 && Double->Reactions.Num() == 0 && Double->BasicActions.Num() == 0);
	TestEqual(TEXT("It is on the Trickster's side"), Double->Team, ESimTeam::Party);
	TestEqual(TEXT("It doesn't count as a living party member"), State.CountLiving(ESimTeam::Party), PartyBefore);
	TestFalse(TEXT("It takes no turns"), State.InitiativeOrder.Contains(DoubleId));
	TestEqual(TEXT("A summon event names it"), ThirdTestCount(Events, ESimEventType::UnitSummoned, Trickster), 1);

	const FSimStatusInstance* BruteTaunt = State.FindUnit(Brute)->FindStatus(ESimStatus::Taunted);
	TestTrue(TEXT("A nearby enemy is Taunted by the double for 1 turn"), BruteTaunt && BruteTaunt->SourceId == DoubleId && BruteTaunt->Duration == 1);
	const FSimStatusInstance* BossTaunt = State.FindUnit(Captain)->FindStatus(ESimStatus::Taunted);
	TestTrue(TEXT("A boss is Taunted for both its turns"), BossTaunt && BossTaunt->SourceId == DoubleId && BossTaunt->Duration == 2);
	TestFalse(TEXT("An enemy out of reach isn't"), State.FindUnit(FarAway)->HasStatus(ESimStatus::Taunted));

	// Allies can't spend help on it.
	const FSimCardDef* MendingWord = Content.FindCard(FName(SimFormulas::MendingWordCardId));
	FString Error;
	TestFalse(TEXT("An ally's heal can't target the double"),
		MendingWord && SimCards::ValidateTarget(State, Content, *State.FindUnit(Mender), *MendingWord, DoubleId, FIntPoint::ZeroValue, Error));

	// A second double replaces the first.
	ThirdTestGiveTurn(State, Trickster);
	T = State.FindUnit(Trickster);
	T->Hand.Reset();
	T->Hand.Add(Decoy);
	T->ResourceCurrent = T->ResourceMax;
	Events.Reset();
	ThirdTestApply(State, Content, FSimCommand::MakePlayCard(Trickster, Decoy, Trickster), Events);
	int32 Living = 0;
	for (const FSimUnit& Unit : State.Units)
	{
		Living += (Unit.bIllusion && Unit.IsAlive()) ? 1 : 0;
	}
	TestEqual(TEXT("One double at a time"), Living, 1);
	TestFalse(TEXT("...the old one is gone"), State.FindUnit(DoubleId)->IsAlive());

	// It survives the first killing blow on 1 HP, not the second.
	const FSimUnit* Fresh = State.Units.FindByPredicate([](const FSimUnit& Unit) { return Unit.bIllusion && Unit.IsAlive(); });
	if (!TestNotNull(TEXT("The new double"), Fresh))
	{
		return false;
	}
	const int32 FreshId = Fresh->Id;
	int32 Landed = 0;
	for (int32 Swing = 0; Swing < 40 && Landed < 2; ++Swing)
	{
		FSimUnit* D = State.FindUnit(FreshId);
		if (!D->IsAlive())
		{
			break;
		}
		D->Stats.Evasion = -50; // every swing lands
		const int32 Before = D->HP;
		ThirdTestGiveTurn(State, Captain);
		FSimUnit* C = State.FindUnit(Captain);
		if (!SimGeo::Adjacent(*C, *D))
		{
			const FIntPoint Offsets[] = { FIntPoint(1, 0), FIntPoint(-1, 0), FIntPoint(0, 1), FIntPoint(0, -1), FIntPoint(1, 1), FIntPoint(-1, -1), FIntPoint(1, -1), FIntPoint(-1, 1) };
			for (const FIntPoint& Offset : Offsets)
			{
				const FSimPos Spot = D->Position + FSimPos(Offset.X, Offset.Y) * SimGeo::TileSize;
				if (SimPathfinding::CanEndOn(State, *C, Spot))
				{
					C->Position = Spot;
					break;
				}
			}
		}
		Events.Reset();
		ThirdTestApply(State, Content, FSimCommand::MakeAttack(Captain, FreshId), Events);
		D = State.FindUnit(FreshId);
		if (D->HP < Before || !D->IsAlive())
		{
			++Landed;
			if (Landed == 1)
			{
				TestTrue(TEXT("The first killing blow leaves it on 1 HP"), D->IsAlive() && D->HP == 1);
				TestEqual(TEXT("...and says so"), ThirdTestCount(Events, ESimEventType::PathTriggered, FreshId, FName(TEXT("DecoyHolds"))), 1);
			}
			else
			{
				TestFalse(TEXT("The second one destroys it"), D->IsAlive());
			}
		}
	}
	TestEqual(TEXT("Two blows landed"), Landed, 2);
	return true;
}
