// Adventuring - automation tests for the Magus and Cleric: Mana, Faith, Shield, Warding Prayer,
// the four paths (Overchannel, Binding Weave, Answered Prayer, Righteous Smite), the Magus basic
// actions (Arcane Ward, Focus) and the party override.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimCardDefs.h"
#include "SimCardGen.h"
#include "SimCards.h"
#include "SimCombat.h"
#include "SimCombatMath.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimController.h"
#include "SimFormulas.h"
#include "SimState.h"
#include "SimTypes.h"
#include "SimUnit.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	bool ClassTestLoadContent(FAutomationTestBase& Test, FSimContent& OutContent)
	{
		TArray<FString> Errors;
		const bool bLoaded = FSimContentLoader::LoadFromDirectory(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")), OutContent, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return bLoaded;
	}

	int32 ClassTestPlace(FAutomationTestBase& Test, const FSimContent& Content, FSimState& State, const TCHAR* TemplateId,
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

	/** Mid-combat: UnitId's turn is open (alone in its group), everyone has a fresh budget. */
	void ClassTestGiveTurn(FSimState& State, int32 UnitId)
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

	void ClassTestSetHP(FSimState& State, int32 UnitId, int32 MaxHP, int32 HP)
	{
		FSimUnit* Unit = State.FindUnit(UnitId);
		Unit->Stats.MaxHP = MaxHP;
		Unit->HP = HP;
	}

	const FSimEvent* ClassTestFind(const TArray<FSimEvent>& Events, ESimEventType Type, int32 SourceId = INDEX_NONE, FName Name = NAME_None)
	{
		for (const FSimEvent& Event : Events)
		{
			if (Event.Type == Type && (SourceId == INDEX_NONE || Event.SourceId == SourceId) && (Name.IsNone() || Event.Name == Name))
			{
				return &Event;
			}
		}
		return nullptr;
	}

	/** Applies Command, answering each reaction window with Policy (an option index or INDEX_NONE). */
	template <typename PolicyType>
	bool ClassTestApply(FSimState& State, const FSimContent& Content, FSimCommand Command, TArray<FSimEvent>& OutEvents,
		TArray<FSimDecision>& OutDecisions, PolicyType&& Policy)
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
			OutDecisions.Add(Decision);
			Command.ReactionAnswers.Add(Policy(Decision));
		}
		return false;
	}

	int32 ClassTestPassAll(const FSimDecision&)
	{
		return INDEX_NONE;
	}

	int32 ClassTestFindOption(const FSimDecision& Decision, ESimReaction Reaction)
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

	bool ClassTestFirstSwingHit(const TArray<FSimEvent>& Events, int32 AttackerId)
	{
		const FSimEvent* Swing = ClassTestFind(Events, ESimEventType::AttackRolled, AttackerId);
		return Swing && Swing->bHit;
	}

	const FName ClassTestOverchannel(TEXT("Overchannel"));
	const FName ClassTestRighteousSmite(TEXT("RighteousSmite"));
	const FName ClassTestBindingWeave(TEXT("BindingWeave"));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimClassContentTest, "Adventuring.Sim.Classes.Content", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimClassContentTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ClassTestLoadContent(*this, Content))
	{
		return false;
	}
	FSimState State;
	State.Grid.Init(SimGeo::Tiles(4), SimGeo::Tiles(1));
	const int32 Evoker = ClassTestPlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(0, 0));
	const int32 Enchanter = ClassTestPlace(*this, Content, State, TEXT("enchanter_magus"), ESimTeam::Party, FIntPoint(1, 0));
	const int32 Mender = ClassTestPlace(*this, Content, State, TEXT("mender_cleric"), ESimTeam::Party, FIntPoint(2, 0));
	const int32 Zealot = ClassTestPlace(*this, Content, State, TEXT("zealot_cleric"), ESimTeam::Party, FIntPoint(3, 0));
	if (Evoker == INDEX_NONE || Enchanter == INDEX_NONE || Mender == INDEX_NONE || Zealot == INDEX_NONE)
	{
		return false;
	}

	const FSimUnit& E = *State.FindUnit(Evoker);
	TestTrue(TEXT("Evoker path"), E.Path == ESimPath::Overchannel);
	TestTrue(TEXT("Enchanter path"), State.FindUnit(Enchanter)->Path == ESimPath::BindingWeave);
	TestEqual(TEXT("Mana max is 6 + 2 x Wits modifier"), E.ResourceMax, 6 + 2 * E.Attributes.Modifier(ESimAttribute::Wits));
	TestEqual(TEXT("Mana starts full"), E.ResourceCurrent, E.ResourceMax);
	TestEqual(TEXT("Mana regains 1 a turn"), E.ResourcePerTurn, 1);
	TestTrue(TEXT("Magi Shield"), E.HasReaction(ESimReaction::Shield));
	TestTrue(TEXT("Magi Arcane Ward"), E.BasicActions.Contains(FName(TEXT("arcane_ward"))));
	TestTrue(TEXT("Magi Focus"), E.BasicActions.Contains(FName(TEXT("focus"))));
	TestFalse(TEXT("Basic actions aren't deck cards"), E.Deck.Contains(FName(TEXT("arcane_ward"))) || E.Deck.Contains(FName(TEXT("focus"))));
	TestEqual(TEXT("Zealots have no basic actions"), State.FindUnit(Zealot)->BasicActions.Num(), 0);
	TestTrue(TEXT("The Mender's basic action is Mending Word"), State.FindUnit(Mender)->BasicActions.Num() == 1
		&& State.FindUnit(Mender)->BasicActions.Contains(FName(SimFormulas::MendingWordCardId)));

	const FSimUnit& M = *State.FindUnit(Mender);
	TestTrue(TEXT("Mender path"), M.Path == ESimPath::Redemption);
	TestTrue(TEXT("Zealot path"), State.FindUnit(Zealot)->Path == ESimPath::RighteousSmite);
	TestEqual(TEXT("Faith max is 6 + Spirit modifier"), M.ResourceMax, 6 + M.Attributes.Modifier(ESimAttribute::Spirit));
	TestEqual(TEXT("Faith starts at 2"), M.ResourceCurrent, 2);
	TestEqual(TEXT("Faith doesn't regain on its own"), M.ResourcePerTurn, 0);
	TestEqual(TEXT("Faith from an ally taking damage"), M.ResourceOnAllyDamaged, 1);
	TestEqual(TEXT("Faith from healing or guarding an ally"), M.ResourceOnSupport, 1);
	TestFalse(TEXT("The Mender lost the damage ward (class roles rework)"), M.HasReaction(ESimReaction::ShieldOfFaith));
	TestFalse(TEXT("The Mender lost Answered Prayer (class roles rework)"), M.HasReaction(ESimReaction::WardingPrayer));
	TestTrue(TEXT("Zealots keep Shield of Faith"), State.FindUnit(Zealot)->HasReaction(ESimReaction::ShieldOfFaith));

	TestNotNull(TEXT("Mending Word exists for Answered Prayer"), Content.FindCard(FName(SimFormulas::MendingWordCardId)));
	TestEqual(TEXT("Empower cap at 1"), SimFormulas::PathEmpowerCap(1), 1);
	TestEqual(TEXT("Empower cap at 5"), SimFormulas::PathEmpowerCap(5), 2);
	TestEqual(TEXT("Empower cap at 11"), SimFormulas::PathEmpowerCap(11), 3);
	TestEqual(TEXT("Overchannel cap at 1"), SimFormulas::OverchannelCap(1), 2);
	TestEqual(TEXT("Overchannel cap at 5"), SimFormulas::OverchannelCap(5), 3);
	TestEqual(TEXT("Overchannel cap at 11"), SimFormulas::OverchannelCap(11), 4);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimClassFaithTest, "Adventuring.Sim.Classes.Faith", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimClassFaithTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ClassTestLoadContent(*this, Content))
	{
		return false;
	}

	// An ally takes damage: +1 Faith within 6 tiles, not past the per-round cap, not from farther away.
	// Mode 0: Cleric 5 tiles away. Mode 1: same, the round's gains already spent. Mode 2: Cleric 8 tiles away.
	for (int32 Mode = 0; Mode < 3; ++Mode)
	{
		bool bChecked = false;
		for (uint64 Seed = 1; Seed < 300 && !bChecked; ++Seed)
		{
			FSimState State;
			State.Grid.Init(SimGeo::Tiles(12), SimGeo::Tiles(3));
			State.SeedRng(Seed);
			const int32 Brute = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(1, 1));
			const int32 Ally = ClassTestPlace(*this, Content, State, TEXT("marksman_rogue"), ESimTeam::Party, FIntPoint(2, 1));
			const int32 Cleric = ClassTestPlace(*this, Content, State, TEXT("zealot_cleric"), ESimTeam::Party, FIntPoint(Mode == 2 ? 10 : 7, 1));
			if (Brute == INDEX_NONE || Ally == INDEX_NONE || Cleric == INDEX_NONE)
			{
				return false;
			}
			ClassTestSetHP(State, Ally, 500, 500);
			ClassTestGiveTurn(State, Brute);
			State.FindUnit(Cleric)->ResourceCurrent = 0;
			State.FindUnit(Cleric)->AllyDamageGainsThisRound = Mode == 1 ? SimFormulas::FaithAllyDamagedPerRound : 0;

			TArray<FSimEvent> Events;
			TArray<FSimDecision> Decisions;
			ClassTestApply(State, Content, FSimCommand::MakeAttack(Brute, Ally), Events, Decisions, ClassTestPassAll);
			const FSimEvent* Damage = ClassTestFind(Events, ESimEventType::Damaged, Brute);
			if (!Damage || Damage->Value + Damage->Absorbed <= 0)
			{
				continue;
			}
			bChecked = true;
			const int32 Expected = Mode == 0 ? 1 : 0;
			TestEqual(FString::Printf(TEXT("Faith from ally damage (mode %d)"), Mode), State.FindUnit(Cleric)->ResourceCurrent, Expected);
		}
		TestTrue(FString::Printf(TEXT("Some seed landed a hit (mode %d)"), Mode), bChecked);
	}

	// Healing someone else: +1 Faith once per card. Healing yourself: nothing.
	for (int32 Mode = 0; Mode < 2; ++Mode)
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(6), SimGeo::Tiles(3));
		State.SeedRng(7);
		const int32 Mender = ClassTestPlace(*this, Content, State, TEXT("mender_cleric"), ESimTeam::Party, FIntPoint(1, 1));
		const int32 Ally = ClassTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(2, 1));
		const int32 Brute = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(5, 1));
		if (Mender == INDEX_NONE || Ally == INDEX_NONE || Brute == INDEX_NONE)
		{
			return false;
		}
		ClassTestGiveTurn(State, Mender);
		ClassTestSetHP(State, Mode == 0 ? Ally : Mender, 40, 10);
		FSimUnit* M = State.FindUnit(Mender);
		M->ResourceCurrent = 4;
		M->Hand = { FName(TEXT("cure_wounds")) };

		TArray<FSimEvent> Events;
		TArray<FSimDecision> Decisions;
		const bool bApplied = ClassTestApply(State, Content, FSimCommand::MakePlayCard(Mender, FName(TEXT("cure_wounds")), Mode == 0 ? Ally : Mender),
			Events, Decisions, ClassTestPassAll);
		TestTrue(TEXT("Cure Wounds played"), bApplied);
		TestNotNull(TEXT("Cure Wounds heals"), ClassTestFind(Events, ESimEventType::Healed, Mender));
		TestEqual(Mode == 0 ? TEXT("Healing an ally: -2 cost, +1 Faith") : TEXT("Healing yourself: -2 cost only"),
			State.FindUnit(Mender)->ResourceCurrent, Mode == 0 ? 3 : 2);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimClassOverchannelTest, "Adventuring.Sim.Classes.Overchannel", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimClassOverchannelTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ClassTestLoadContent(*this, Content))
	{
		return false;
	}

	struct FCase
	{
		const TCHAR* Card;
		int32 Mana;
		int32 Empower;
		int32 ExpectedDice;
		const TCHAR* What;
	};
	const FCase Cases[] = {
		{ TEXT("firebolt"), 6, 1, 1, TEXT("Empower 1 buys 1 die") },
		{ TEXT("firebolt"), 6, 9, 2, TEXT("Capped at 2 dice at level 1") },
		{ TEXT("firebolt"), 2, 1, 0, TEXT("Limited by the Mana left after the cost") },
		{ TEXT("firebolt"), 6, 0, 0, TEXT("No empower, no Overchannel") },
		{ TEXT("slow"), 6, 2, 0, TEXT("Not a damage spell") },
	};
	for (const FCase& Case : Cases)
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(8), SimGeo::Tiles(3));
		State.SeedRng(3);
		const int32 Evoker = ClassTestPlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(1, 1));
		const int32 Brute = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(5, 1));
		if (Evoker == INDEX_NONE || Brute == INDEX_NONE)
		{
			return false;
		}
		ClassTestSetHP(State, Brute, 500, 500);
		ClassTestGiveTurn(State, Evoker);
		FSimUnit* E = State.FindUnit(Evoker);
		E->ResourceCurrent = Case.Mana;
		E->Hand = { FName(Case.Card) };
		const FSimCardDef* Card = Content.FindCard(FName(Case.Card));
		if (!Card)
		{
			AddError(FString::Printf(TEXT("Missing card '%s'"), Case.Card));
			return false;
		}

		FSimCommand Command = FSimCommand::MakePlayCard(Evoker, Card->Id, Brute);
		Command.Empower = Case.Empower;
		TArray<FSimEvent> Events;
		TArray<FSimDecision> Decisions;
		TestTrue(FString::Printf(TEXT("%s played"), Case.Card), ClassTestApply(State, Content, Command, Events, Decisions, ClassTestPassAll));

		const FSimEvent* Triggered = ClassTestFind(Events, ESimEventType::PathTriggered, Evoker, ClassTestOverchannel);
		if (Case.ExpectedDice > 0)
		{
			TestTrue(Case.What, Triggered && Triggered->Value == Case.ExpectedDice);
			TestTrue(TEXT("Once per turn"), State.FindUnit(Evoker)->Budget.bPathBonusUsed);
		}
		else
		{
			TestNull(Case.What, Triggered);
		}
		TestEqual(FString::Printf(TEXT("Mana after: %s"), Case.What), State.FindUnit(Evoker)->ResourceCurrent,
			Case.Mana - Card->Cost - Case.ExpectedDice);
		TestEqual(TEXT("The empower never outlives the command"), State.PendingEmpower, 0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimClassBindingWeaveTest, "Adventuring.Sim.Classes.BindingWeave", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimClassBindingWeaveTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ClassTestLoadContent(*this, Content))
	{
		return false;
	}

	// The Enchanter ends its turn; the brute starts its turn Slowed by the Enchanter.
	// Mode 0: +1 Mana. Mode 1: the round's 2 gains are spent. Mode 2: someone else's Slow (an Evoker): no Mana.
	for (int32 Mode = 0; Mode < 3; ++Mode)
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(8), SimGeo::Tiles(3));
		State.SeedRng(5);
		const int32 Caster = ClassTestPlace(*this, Content, State, Mode == 2 ? TEXT("evoker_magus") : TEXT("enchanter_magus"), ESimTeam::Party, FIntPoint(1, 1));
		const int32 Brute = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(6, 1));
		if (Caster == INDEX_NONE || Brute == INDEX_NONE)
		{
			return false;
		}
		ClassTestGiveTurn(State, Caster);
		FSimUnit* C = State.FindUnit(Caster);
		C->ResourceCurrent = 2;
		C->WeaveGainsThisRound = Mode == 1 ? SimFormulas::BindingWeavePerRound : 0;
		C->DrawPile = { FName(TEXT("arcane_darts")) };
		const int32 HandBefore = C->Hand.Num();
		FSimStatusInstance Slowed;
		Slowed.Status = ESimStatus::Slowed;
		Slowed.Duration = 2;
		Slowed.SourceId = Caster;
		State.FindUnit(Brute)->Statuses.Add(Slowed);

		TArray<FSimEvent> Events;
		TArray<FSimDecision> Decisions;
		TestTrue(TEXT("End turn"), ClassTestApply(State, Content, FSimCommand::MakeEndTurn(Caster), Events, Decisions, ClassTestPassAll));

		const FSimEvent* Control = ClassTestFind(Events, ESimEventType::TurnUnderControl, Caster);
		TestTrue(FString::Printf(TEXT("The brute's turn starts under the caster's control (mode %d)"), Mode),
			Control && Control->TargetId == Brute && Control->Status == ESimStatus::Slowed);
		const FSimEvent* Weave = ClassTestFind(Events, ESimEventType::PathTriggered, Caster, ClassTestBindingWeave);
		if (Mode == 0)
		{
			TestNotNull(TEXT("Binding Weave triggers"), Weave);
			TestEqual(TEXT("Binding Weave: draws a card"), State.FindUnit(Caster)->Hand.Num(), HandBefore + 1);
			TestEqual(TEXT("Counted against the round"), State.FindUnit(Caster)->WeaveGainsThisRound, 1);
		}
		else
		{
			TestNull(FString::Printf(TEXT("No Binding Weave (mode %d)"), Mode), Weave);
			TestEqual(FString::Printf(TEXT("No draw (mode %d)"), Mode), State.FindUnit(Caster)->Hand.Num(), HandBefore);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimClassWardingPrayerTest, "Adventuring.Sim.Classes.WardingPrayer", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimClassWardingPrayerTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ClassTestLoadContent(*this, Content))
	{
		return false;
	}

	// Warding Prayer (class roles rework: the Mender's Answered Prayer, moved to the Oracle). The brute hits an ally from
	// just above half HP. Mode 0: Cure Wounds in hand and a use left: offered, cast, a use spent. Mode 1: no uses left
	// (SimFormulas::WardingPrayerUses a fight): not offered. Mode 2: a Mender in the Oracle's place is never asked.
	for (int32 Mode = 0; Mode < 3; ++Mode)
	{
		bool bChecked = false;
		for (uint64 Seed = 1; Seed < 300 && !bChecked; ++Seed)
		{
			FSimState State;
			State.Grid.Init(SimGeo::Tiles(8), SimGeo::Tiles(3));
			State.SeedRng(Seed);
			const int32 Brute = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(1, 1));
			const int32 Ally = ClassTestPlace(*this, Content, State, TEXT("marksman_rogue"), ESimTeam::Party, FIntPoint(2, 1));
			const int32 Cleric = ClassTestPlace(*this, Content, State, Mode == 2 ? TEXT("mender_cleric") : TEXT("oracle_cleric"), ESimTeam::Party, FIntPoint(4, 1));
			if (Brute == INDEX_NONE || Ally == INDEX_NONE || Cleric == INDEX_NONE)
			{
				return false;
			}
			ClassTestSetHP(State, Ally, 60, 31);
			ClassTestGiveTurn(State, Brute);
			FSimUnit* C = State.FindUnit(Cleric);
			C->ResourceCurrent = 4;
			C->Hand = { FName(TEXT("cure_wounds")) };
			C->DiscardPile.Reset();
			C->WardingPrayersLeft = Mode == 1 ? 0 : 1;

			TArray<FSimEvent> Events;
			TArray<FSimDecision> Decisions;
			ClassTestApply(State, Content, FSimCommand::MakeAttack(Brute, Ally), Events, Decisions,
				[](const FSimDecision& Decision) { return Decision.Window == ESimReactionWindow::AllyWounded ? 0 : INDEX_NONE; });

			const FSimUnit* Hurt = State.FindUnit(Ally);
			const FSimDecision* Prayer = Decisions.FindByPredicate([](const FSimDecision& Decision) { return Decision.Window == ESimReactionWindow::AllyWounded; });
			const FSimEvent* Damage = ClassTestFind(Events, ESimEventType::Damaged, Brute);
			if (!Damage || Damage->Value <= 0 || !Hurt->IsAlive() || !Hurt->IsBloodied())
			{
				continue;
			}
			bChecked = true;
			if (Mode != 0)
			{
				TestNull(FString::Printf(TEXT("No Warding Prayer (mode %d)"), Mode), Prayer);
				continue;
			}
			if (!TestNotNull(TEXT("Warding Prayer offered"), Prayer))
			{
				break;
			}
			TestEqual(TEXT("The Oracle is asked"), Prayer->ReactorId, Cleric);
			TestTrue(TEXT("Cure Wounds only (no Mending Word for an Oracle)"), Prayer->Options.Num() == 1 && Prayer->Options[0].CardId == FName(TEXT("cure_wounds")));
			TestTrue(TEXT("Cure Wounds discarded"), State.FindUnit(Cleric)->DiscardPile.Contains(FName(TEXT("cure_wounds"))));
			TestNotNull(TEXT("ReactionUsed: Warding Prayer"), ClassTestFind(Events, ESimEventType::ReactionUsed, Cleric, FName(TEXT("WardingPrayer"))));
			const FSimEvent* Healed = ClassTestFind(Events, ESimEventType::Healed, Cleric);
			TestTrue(TEXT("The ally is healed"), Healed && Healed->TargetId == Ally && Healed->Value > 0);
			TestTrue(TEXT("The Oracle's reaction is spent"), State.FindUnit(Cleric)->Budget.bReactionUsed);
			TestEqual(TEXT("A use is spent"), State.FindUnit(Cleric)->WardingPrayersLeft, 0);
		}
		TestTrue(FString::Printf(TEXT("Some seed wounded the ally (mode %d)"), Mode), bChecked);
	}
	TestEqual(TEXT("Uses at L1"), SimFormulas::WardingPrayerUses(1), 1);
	TestEqual(TEXT("Uses at L5"), SimFormulas::WardingPrayerUses(5), 2);
	TestEqual(TEXT("Uses at L11"), SimFormulas::WardingPrayerUses(11), 3);
	TestEqual(TEXT("Uses at L17"), SimFormulas::WardingPrayerUses(17), 4);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimClassRighteousSmiteTest, "Adventuring.Sim.Classes.RighteousSmite", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimClassRighteousSmiteTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ClassTestLoadContent(*this, Content))
	{
		return false;
	}

	// Mode 0: Attack with Empower 2 and 4 Faith. Mode 1: Empower 9 is capped at 2. Mode 2: no empower.
	for (int32 Mode = 0; Mode < 3; ++Mode)
	{
		bool bChecked = false;
		for (uint64 Seed = 1; Seed < 300 && !bChecked; ++Seed)
		{
			FSimState State;
			State.Grid.Init(SimGeo::Tiles(6), SimGeo::Tiles(3));
			State.SeedRng(Seed);
			const int32 Zealot = ClassTestPlace(*this, Content, State, TEXT("zealot_cleric"), ESimTeam::Party, FIntPoint(1, 1));
			const int32 Brute = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(2, 1));
			const int32 Ally = ClassTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(0, 2));
			if (Zealot == INDEX_NONE || Brute == INDEX_NONE || Ally == INDEX_NONE)
			{
				return false;
			}
			ClassTestSetHP(State, Brute, 500, 500);
			ClassTestSetHP(State, Ally, 40, 10);
			ClassTestGiveTurn(State, Zealot);
			State.FindUnit(Zealot)->ResourceCurrent = 4;

			FSimCommand Command = FSimCommand::MakeAttack(Zealot, Brute);
			Command.Empower = Mode == 0 ? 2 : (Mode == 1 ? 9 : 0);
			TArray<FSimEvent> Events;
			TArray<FSimDecision> Decisions;
			ClassTestApply(State, Content, Command, Events, Decisions, ClassTestPassAll);
			if (!ClassTestFirstSwingHit(Events, Zealot))
			{
				continue;
			}
			bChecked = true;
			const FSimEvent* Smite = ClassTestFind(Events, ESimEventType::PathTriggered, Zealot, ClassTestRighteousSmite);
			if (Mode == 2)
			{
				TestNull(TEXT("No empower, no smite"), Smite);
				TestEqual(TEXT("Faith untouched"), State.FindUnit(Zealot)->ResourceCurrent, 4);
				continue;
			}
			// Tuning batch 3: the smite cap at L1 is 1 die (PathEmpowerCap), so both empowers spend 1 Faith.
			const int32 Cap = SimFormulas::PathEmpowerCap(1);
			TestTrue(FString::Printf(TEXT("Smite for the capped dice (mode %d)"), Mode), Smite && Smite->Value == FMath::Min(Cap, Mode == 0 ? 2 : 9));
			TestEqual(TEXT("Faith spent up to the cap"), State.FindUnit(Zealot)->ResourceCurrent, 4 - FMath::Min(Cap, Mode == 0 ? 2 : 9));
			const FSimEvent* Healed = ClassTestFind(Events, ESimEventType::Healed, Zealot);
			TestTrue(TEXT("The hurt ally nearby heals"), Healed && Healed->TargetId == Ally && Healed->Value >= 1);
		}
		TestTrue(FString::Printf(TEXT("Some seed hit (mode %d)"), Mode), bChecked);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimClassShieldTest, "Adventuring.Sim.Classes.Shield", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimClassShieldTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ClassTestLoadContent(*this, Content))
	{
		return false;
	}

	// Mode 0: 5 Mana, Shield is offered and taken. Mode 1: no Mana, no Shield.
	for (int32 Mode = 0; Mode < 2; ++Mode)
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(6), SimGeo::Tiles(3));
		State.SeedRng(11);
		const int32 Brute = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(1, 1));
		const int32 Evoker = ClassTestPlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(2, 1));
		if (Brute == INDEX_NONE || Evoker == INDEX_NONE)
		{
			return false;
		}
		ClassTestSetHP(State, Evoker, 500, 500);
		ClassTestGiveTurn(State, Brute);
		State.FindUnit(Evoker)->ResourceCurrent = Mode == 0 ? 5 : 0;

		TArray<FSimEvent> Events;
		TArray<FSimDecision> Decisions;
		ClassTestApply(State, Content, FSimCommand::MakeAttack(Brute, Evoker), Events, Decisions,
			[](const FSimDecision& Decision) { return ClassTestFindOption(Decision, ESimReaction::Shield); });

		// Collision combat: Shield answers a blow that connected, with a ward that cuts it and every hit until the Magus's turn.
		const FSimDecision* Offered = Decisions.FindByPredicate([](const FSimDecision& Decision)
		{
			return Decision.Window == ESimReactionWindow::AttackHit && ClassTestFindOption(Decision, ESimReaction::Shield) != INDEX_NONE;
		});
		if (Mode == 1)
		{
			TestNull(TEXT("No Mana, no Shield"), Offered);
			continue;
		}
		TestNotNull(TEXT("Shield offered when the blow lands"), Offered);
		const FSimUnit* E = State.FindUnit(Evoker);
		const int32 Ward = FMath::Max(1, E->Stats.Proficiency + E->Attributes.Modifier(E->GoverningAttribute) + SimFormulas::ShieldFlatReduction);
		const FSimEvent* Used = ClassTestFind(Events, ESimEventType::ReactionUsed, Evoker, FName(TEXT("Shield")));
		TestTrue(TEXT("Shield: a ward of proficiency + Wits + 2"), Used && Used->Value == Ward);
		TestEqual(TEXT("Shield costs 1 Mana"), E->ResourceCurrent, 4);
		const FSimEvent* Prevented = ClassTestFind(Events, ESimEventType::DamagePrevented, Evoker);
		TestTrue(TEXT("The ward cuts the blow"), Prevented && Prevented->Value > 0 && Prevented->Value <= Ward);
		TestEqual(TEXT("Shield lingers until the Magus's next turn"), E->ShieldWard, Ward);

		// A second attacker before the Magus's turn still meets the ward, with no second Shield.
		const int32 Second = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(3, 1));
		if (Second == INDEX_NONE)
		{
			return false;
		}
		ClassTestGiveTurn(State, Second);
		TArray<FSimEvent> SecondEvents;
		TArray<FSimDecision> SecondDecisions;
		ClassTestApply(State, Content, FSimCommand::MakeAttack(Second, Evoker), SecondEvents, SecondDecisions, ClassTestPassAll);
		TestFalse(TEXT("Shield isn't offered while the ward holds"), SecondDecisions.ContainsByPredicate([](const FSimDecision& Decision)
		{
			return ClassTestFindOption(Decision, ESimReaction::Shield) != INDEX_NONE;
		}));
		TestNull(TEXT("Shield isn't paid twice"), ClassTestFind(SecondEvents, ESimEventType::ReactionUsed, Evoker, FName(TEXT("Shield"))));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimClassBasicActionsTest, "Adventuring.Sim.Classes.BasicActions", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimClassBasicActionsTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ClassTestLoadContent(*this, Content))
	{
		return false;
	}
	const FName WardId(TEXT("arcane_ward"));
	const FName FocusId(TEXT("focus"));

	// Rules: Focus and Arcane Ward pay, use their slots, never touch the hand, and Silenced only stops the spell.
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(8), SimGeo::Tiles(3));
		State.SeedRng(5);
		const int32 Evoker = ClassTestPlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(0, 1));
		const int32 Mender = ClassTestPlace(*this, Content, State, TEXT("mender_cleric"), ESimTeam::Party, FIntPoint(1, 1));
		const int32 Brute = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(6, 1));
		if (Evoker == INDEX_NONE || Mender == INDEX_NONE || Brute == INDEX_NONE)
		{
			return false;
		}
		ClassTestGiveTurn(State, Evoker);
		FSimUnit* E = State.FindUnit(Evoker);
		E->ResourceCurrent = 3;
		const int32 HandBefore = E->Hand.Num();
		const int32 WitsMod = E->Attributes.Modifier(ESimAttribute::Wits);

		TArray<FSimEvent> Events;
		TArray<FSimDecision> Decisions;
		TestTrue(TEXT("Focus applies"), ClassTestApply(State, Content, FSimCommand::MakeBasicAction(Evoker, FocusId, Evoker), Events, Decisions, ClassTestPassAll));
		E = State.FindUnit(Evoker);
		TestEqual(TEXT("Focus: +1 Mana"), E->ResourceCurrent, 4);
		TestTrue(TEXT("Focus uses the quick action"), E->Budget.bQuickUsed);
		TestNotNull(TEXT("BasicActionUsed event"), ClassTestFind(Events, ESimEventType::BasicActionUsed, Evoker, FocusId));
		TestNull(TEXT("Not a card play"), ClassTestFind(Events, ESimEventType::CardPlayed, Evoker));
		TestEqual(TEXT("Hand untouched"), E->Hand.Num(), HandBefore);
		TestFalse(TEXT("Focus only once a turn"), ClassTestApply(State, Content, FSimCommand::MakeBasicAction(Evoker, FocusId, Evoker), Events, Decisions, ClassTestPassAll));

		Events.Reset();
		TestTrue(TEXT("Arcane Ward applies"), ClassTestApply(State, Content, FSimCommand::MakeBasicAction(Evoker, WardId, Evoker), Events, Decisions, ClassTestPassAll));
		E = State.FindUnit(Evoker);
		TestEqual(TEXT("Arcane Ward costs 1 Mana"), E->ResourceCurrent, 3);
		TestTrue(TEXT("Arcane Ward uses the bonus action"), E->Budget.bBonusUsed);
		TestTrue(TEXT("Arcane Ward: 1d6 + Wits Guard"), E->Guard >= 1 + WitsMod && E->Guard <= 6 + WitsMod);

		TestFalse(TEXT("A Cleric has no Arcane Ward"), ClassTestApply(State, Content, FSimCommand::MakeBasicAction(Mender, WardId, Mender), Events, Decisions, ClassTestPassAll));

		// Silenced: the spell is blocked, Focus is not.
		ClassTestGiveTurn(State, Evoker);
		FSimStatusInstance Silence;
		Silence.Status = ESimStatus::Silenced;
		Silence.Duration = 2;
		Silence.SourceId = Brute;
		State.FindUnit(Evoker)->Statuses.Add(Silence);
		FString Error;
		TestFalse(TEXT("Silenced: no Arcane Ward"), SimCards::CanUseBasicAction(State, Content, *State.FindUnit(Evoker), *Content.FindCard(WardId), Error));
		TestTrue(TEXT("Silenced: Focus still works"), SimCards::CanUseBasicAction(State, Content, *State.FindUnit(Evoker), *Content.FindCard(FocusId), Error));
	}

	// AI: with the attack spent and an enemy close, Focus first, then Arcane Ward, then end the turn.
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(8), SimGeo::Tiles(3));
		State.SeedRng(6);
		const int32 Evoker = ClassTestPlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(0, 1));
		const int32 Brute = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(5, 1));
		if (Evoker == INDEX_NONE || Brute == INDEX_NONE)
		{
			return false;
		}
		ClassTestGiveTurn(State, Evoker);
		FSimUnit* E = State.FindUnit(Evoker);
		E->Hand.Reset();
		E->Budget.bPrimaryUsed = true;
		E->ResourceCurrent = 4;

		FSimBasicAI AI;
		TArray<FSimEvent> Events;
		TArray<FSimDecision> Decisions;
		const FSimCommand First = AI.ChooseCommand(State, Content, Evoker);
		TestTrue(TEXT("AI Focuses first"), First.Type == ESimCommandType::BasicAction && First.CardId == FocusId);
		ClassTestApply(State, Content, First, Events, Decisions, ClassTestPassAll);
		const FSimCommand Second = AI.ChooseCommand(State, Content, Evoker);
		TestTrue(TEXT("AI wards before ending the turn"), Second.Type == ESimCommandType::BasicAction && Second.CardId == WardId);
		ClassTestApply(State, Content, Second, Events, Decisions, ClassTestPassAll);
		TestTrue(TEXT("AI then ends the turn"), AI.ChooseCommand(State, Content, Evoker).Type == ESimCommandType::EndTurn);

		// With only 1 Mana it keeps it for Shield instead of warding.
		ClassTestGiveTurn(State, Evoker);
		E = State.FindUnit(Evoker);
		E->Hand.Reset();
		E->Budget.bPrimaryUsed = true;
		E->Budget.bQuickUsed = true;
		E->ResourceCurrent = 1;
		TestTrue(TEXT("AI keeps the last Mana for Shield"), AI.ChooseCommand(State, Content, Evoker).Type == ESimCommandType::EndTurn);
	}

	// Mender: Mending Word as a basic action, with the Mender's extra heal dice; the AI uses it on a hurt ally.
	{
		const FName MendId(SimFormulas::MendingWordCardId);
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(8), SimGeo::Tiles(3));
		State.SeedRng(7);
		const int32 Mender = ClassTestPlace(*this, Content, State, TEXT("mender_cleric"), ESimTeam::Party, FIntPoint(0, 1));
		const int32 Ally = ClassTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(2, 1));
		const int32 Brute = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(7, 1));
		if (Mender == INDEX_NONE || Ally == INDEX_NONE || Brute == INDEX_NONE)
		{
			return false;
		}
		const FSimUnit& M = *State.FindUnit(Mender);
		const int32 SpiritMod = M.Attributes.Modifier(M.GoverningAttribute);
		const int32 Dice = 1 + SimFormulas::MenderHealDice(M.Level);

		FSimBasicAI AI;
		ClassTestGiveTurn(State, Mender);
		State.FindUnit(Mender)->Hand.Reset();
		State.FindUnit(Mender)->ResourceCurrent = 3;
		State.FindUnit(Ally)->HP = 5;
		const FSimCommand Command = AI.ChooseCommand(State, Content, Mender);
		TestTrue(TEXT("AI casts Mending Word on the hurt ally"), Command.Type == ESimCommandType::BasicAction && Command.CardId == MendId && Command.TargetId == Ally);

		TArray<FSimEvent> Events;
		TArray<FSimDecision> Decisions;
		TestTrue(TEXT("Mending Word applies"), ClassTestApply(State, Content, FSimCommand::MakeBasicAction(Mender, MendId, Ally), Events, Decisions, ClassTestPassAll));
		const FSimEvent* Healed = ClassTestFind(Events, ESimEventType::Healed, Mender);
		TestTrue(TEXT("Heals 1d4 + 1d4 (Mender) + Spirit"), Healed && Healed->Value >= Dice + SpiritMod && Healed->Value <= 4 * Dice + SpiritMod);
		TestEqual(TEXT("Costs 1 Faith, and healing an ally gives 1 back"), State.FindUnit(Mender)->ResourceCurrent, 3);
		TestTrue(TEXT("Uses the quick action"), State.FindUnit(Mender)->Budget.bQuickUsed);

		// Nobody hurt enough: no heal.
		ClassTestGiveTurn(State, Mender);
		State.FindUnit(Ally)->HP = State.FindUnit(Ally)->Stats.MaxHP - 1;
		const FSimCommand Idle = AI.ChooseCommand(State, Content, Mender);
		TestFalse(TEXT("No Mending Word on a scratch"), Idle.Type == ESimCommandType::BasicAction && Idle.CardId == MendId);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimClassShieldOfFaithTest, "Adventuring.Sim.Classes.ShieldOfFaith", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimClassShieldOfFaithTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ClassTestLoadContent(*this, Content))
	{
		return false;
	}

	// Mode 0: the Cleric stands ShieldOfFaithRange tiles from the ally and wards it. Mode 1: one tile further, out of range.
	for (int32 Mode = 0; Mode < 2; ++Mode)
	{
		bool bChecked = false;
		for (uint64 Seed = 1; Seed < 300 && !bChecked; ++Seed)
		{
			FSimState State;
			State.Grid.Init(SimGeo::Tiles(10), SimGeo::Tiles(3));
			State.SeedRng(Seed);
			const int32 Brute = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(1, 1));
			const int32 Ally = ClassTestPlace(*this, Content, State, TEXT("marksman_rogue"), ESimTeam::Party, FIntPoint(2, 1));
			// Mode 0: next to the ally (0.7 m apart, inside Shield of Faith's 1.5 m). Mode 1: a tile further (2.2 m, outside).
			const int32 Cleric = ClassTestPlace(*this, Content, State, TEXT("zealot_cleric"), ESimTeam::Party, FIntPoint(Mode == 0 ? 3 : 4, 1));
			if (Brute == INDEX_NONE || Ally == INDEX_NONE || Cleric == INDEX_NONE)
			{
				return false;
			}
			ClassTestSetHP(State, Ally, 500, 500);
			ClassTestGiveTurn(State, Brute);

			TArray<FSimEvent> Events;
			TArray<FSimDecision> Decisions;
			ClassTestApply(State, Content, FSimCommand::MakeAttack(Brute, Ally), Events, Decisions,
				[Cleric](const FSimDecision& Decision) { return Decision.ReactorId == Cleric ? ClassTestFindOption(Decision, ESimReaction::ShieldOfFaith) : INDEX_NONE; });
			if (!ClassTestFirstSwingHit(Events, Brute))
			{
				continue;
			}
			bChecked = true;
			const FSimDecision* Asked = Decisions.FindByPredicate([Cleric](const FSimDecision& Decision) { return Decision.ReactorId == Cleric; });
			if (Mode == 1)
			{
				TestNull(TEXT("Out of range: not asked"), Asked);
				continue;
			}
			TestTrue(TEXT("Warding Prayer offered on the hit"), Asked && Asked->Window == ESimReactionWindow::AttackHit);
			const FSimUnit* C = State.FindUnit(Cleric);
			const int32 Expected = FMath::Max(1, C->Stats.Proficiency + C->Attributes.Modifier(ESimAttribute::Spirit));
			const FSimEvent* Used = ClassTestFind(Events, ESimEventType::ReactionUsed, Cleric, FName(TEXT("ShieldOfFaith")));
			TestTrue(TEXT("Warding Prayer reduces by proficiency + Spirit"), Used && Used->Value == Expected);
			TestTrue(TEXT("The Cleric's reaction is spent"), C->Budget.bReactionUsed);
		}
		TestTrue(FString::Printf(TEXT("Some seed hit (mode %d)"), Mode), bChecked);
	}

	// Class roles rework: the Mender no longer has the damage ward, bloodied ally or not.
	for (uint64 Seed = 1; Seed < 300; ++Seed)
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(10), SimGeo::Tiles(3));
		State.SeedRng(Seed);
		const int32 Brute = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(1, 1));
		const int32 Ally = ClassTestPlace(*this, Content, State, TEXT("marksman_rogue"), ESimTeam::Party, FIntPoint(2, 1));
		const int32 Mender = ClassTestPlace(*this, Content, State, TEXT("mender_cleric"), ESimTeam::Party, FIntPoint(3, 1));
		if (Brute == INDEX_NONE || Ally == INDEX_NONE || Mender == INDEX_NONE)
		{
			return false;
		}
		ClassTestSetHP(State, Ally, 500, 240);
		ClassTestGiveTurn(State, Brute);
		TArray<FSimEvent> Events;
		TArray<FSimDecision> Decisions;
		ClassTestApply(State, Content, FSimCommand::MakeAttack(Brute, Ally), Events, Decisions, ClassTestPassAll);
		if (!ClassTestFirstSwingHit(Events, Brute))
		{
			continue;
		}
		const FSimDecision* Asked = Decisions.FindByPredicate([Mender](const FSimDecision& Decision)
		{
			return Decision.ReactorId == Mender && ClassTestFindOption(Decision, ESimReaction::ShieldOfFaith) != INDEX_NONE;
		});
		TestNull(TEXT("Mender: no Shield of Faith"), Asked);
		break;
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimClassPartyOverrideTest, "Adventuring.Sim.Classes.PartyOverride", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimClassPartyOverrideTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ClassTestLoadContent(*this, Content))
	{
		return false;
	}
	const FName ScenarioId(TEXT("bandit_ambush_l5"));
	const FSimScenarioDef* Scenario = Content.FindScenario(ScenarioId);
	if (!TestNotNull(TEXT("Scenario exists"), Scenario))
	{
		return false;
	}
	TArray<const FSimPlacementDef*> PartySlots;
	int32 EnemyCount = 0;
	for (const FSimPlacementDef& Placement : Scenario->Placements)
	{
		if (Placement.Team == ESimTeam::Party)
		{
			PartySlots.Add(&Placement);
		}
		else
		{
			++EnemyCount;
		}
	}

	auto PartyOf = [](const FSimState& State)
	{
		TArray<const FSimUnit*> Party;
		for (const FSimUnit& Unit : State.Units)
		{
			if (Unit.Team == ESimTeam::Party)
			{
				Party.Add(&Unit);
			}
		}
		return Party;
	};

	const TArray<FName> Lineup = { FName(TEXT("guardian_warrior")), FName(TEXT("mender_cleric")), FName(TEXT("assassin_rogue")), FName(TEXT("evoker_magus")) };
	{
		FSimState State;
		TArray<FString> Errors;
		TestTrue(TEXT("Builds with a party override"), FSimScenarioBuilder::Build(Content, ScenarioId, 1, Lineup, State, Errors));
		const TArray<const FSimUnit*> Party = PartyOf(State);
		TestEqual(TEXT("Four heroes"), Party.Num(), Lineup.Num());
		for (int32 Index = 0; Index < Party.Num() && Index < PartySlots.Num() && Index < Lineup.Num(); ++Index)
		{
			TestEqual(FString::Printf(TEXT("Hero %d is from the lineup"), Index), Party[Index]->TemplateId, Lineup[Index]);
			TestTrue(FString::Printf(TEXT("Hero %d stands on the scenario's party spot (give or take the lineup's loosening)"), Index),
				SimGeo::Distance(Party[Index]->Position, PartySlots[Index]->Position) <= FSimScenarioBuilder::LineupJitter + SimGeo::Epsilon);
			TestEqual(FString::Printf(TEXT("Hero %d keeps the placement's level"), Index), Party[Index]->Level, PartySlots[Index]->Level.Get(Party[Index]->Level));
		}
		TestEqual(TEXT("Enemies untouched"), State.Units.Num() - Party.Num(), EnemyCount);
	}
	{
		FSimState State;
		TArray<FString> Errors;
		const TArray<FName> Pair = { FName(TEXT("evoker_magus")), FName(TEXT("zealot_cleric")) };
		TestTrue(TEXT("A smaller party builds"), FSimScenarioBuilder::Build(Content, ScenarioId, 1, Pair, State, Errors));
		TestEqual(TEXT("Two heroes"), PartyOf(State).Num(), 2);
	}
	{
		FSimState State;
		TArray<FString> Errors;
		TArray<FName> TooMany = Lineup;
		while (TooMany.Num() <= PartySlots.Num())
		{
			TooMany.Add(FName(TEXT("enchanter_magus")));
		}
		// Party size is a campaign setting: extra heroes get spots generated next to the scenario's own.
		TestTrue(TEXT("More heroes than party tiles get added spots"), FSimScenarioBuilder::Build(Content, ScenarioId, 1, TooMany, State, Errors));
		TestEqual(TEXT("Every hero placed"), PartyOf(State).Num(), TooMany.Num());
	}
	{
		// Only a map with no free tile left is an error: the 6x4 duel can't hold 30 heroes.
		FSimState State;
		TArray<FString> Errors;
		TArray<FName> Crowd;
		Crowd.Init(FName(TEXT("enchanter_magus")), 30);
		TestFalse(TEXT("More heroes than the map holds is an error"),
			FSimScenarioBuilder::Build(Content, FName(TEXT("duel_guardian_vs_brute")), 1, Crowd, State, Errors));
	}
	{
		FSimState State;
		TArray<FString> Errors;
		TestTrue(TEXT("No override builds"), FSimScenarioBuilder::Build(Content, ScenarioId, 1, TArray<FName>(), State, Errors));
		const TArray<const FSimUnit*> Party = PartyOf(State);
		TestTrue(TEXT("No override keeps the scenario's heroes"), Party.Num() == PartySlots.Num() && Party.Num() > 0
			&& Party[0]->TemplateId == PartySlots[0]->Template);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimClassCombosTest, "Adventuring.Sim.Classes.Combos", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimClassCombosTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ClassTestLoadContent(*this, Content))
	{
		return false;
	}
	auto AddStatus = [](FSimState& State, int32 TargetId, ESimStatus Status, int32 SourceId)
	{
		FSimStatusInstance Instance;
		Instance.Status = Status;
		Instance.Duration = 2;
		Instance.SourceId = SourceId;
		State.FindUnit(TargetId)->Statuses.Add(Instance);
	};

	// Who an Exposed or held enemy counts as set up for.
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(8), SimGeo::Tiles(3));
		State.SeedRng(1);
		const int32 Evoker = ClassTestPlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(0, 0));
		const int32 Enchanter = ClassTestPlace(*this, Content, State, TEXT("enchanter_magus"), ESimTeam::Party, FIntPoint(0, 2));
		const int32 Berserker = ClassTestPlace(*this, Content, State, TEXT("berserker_warrior"), ESimTeam::Party, FIntPoint(3, 1));
		const int32 Brute = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(4, 1));
		const int32 Archer = ClassTestPlace(*this, Content, State, TEXT("bandit_archer"), ESimTeam::Enemy, FIntPoint(7, 1));
		if (Evoker == INDEX_NONE || Enchanter == INDEX_NONE || Berserker == INDEX_NONE || Brute == INDEX_NONE || Archer == INDEX_NONE)
		{
			return false;
		}
		AddStatus(State, Brute, ESimStatus::Exposed, Evoker);
		const FSimUnit& B = *State.FindUnit(Brute);
		TestTrue(TEXT("Exposed counts for an ally's weapon attack"), SimCombatMath::IsExposedFor(*State.FindUnit(Berserker), B, true));
		TestFalse(TEXT("Exposed doesn't count for a spell"), SimCombatMath::IsExposedFor(*State.FindUnit(Berserker), B, false));
		TestFalse(TEXT("Exposed doesn't count for the hero that exposed it"), SimCombatMath::IsExposedFor(*State.FindUnit(Evoker), B, true));
		TestFalse(TEXT("Not held yet"), SimCombatMath::IsHeldFor(State, *State.FindUnit(Berserker), B));

		AddStatus(State, Brute, ESimStatus::Slowed, Enchanter);
		TestTrue(TEXT("Slowed by an ally counts as held"), SimCombatMath::IsHeldFor(State, *State.FindUnit(Berserker), *State.FindUnit(Brute)));
		TestFalse(TEXT("Held doesn't count for the hero that held it"), SimCombatMath::IsHeldFor(State, *State.FindUnit(Enchanter), *State.FindUnit(Brute)));
		AddStatus(State, Berserker, ESimStatus::Slowed, Archer);
		TestTrue(TEXT("Enemies combo too: the archer's Slow sets the hero up for the brute"), SimCombatMath::IsHeldFor(State, *State.FindUnit(Brute), *State.FindUnit(Berserker)));
		TestFalse(TEXT("The hero's own side never sets it up for its allies"), SimCombatMath::IsHeldFor(State, *State.FindUnit(Evoker), *State.FindUnit(Berserker)));
	}

	// An Evoker spell that hits exposes; a Berserker hit on the exposed enemy ignores Armor and builds extra Fury.
	bool bSawExpose = false;
	bool bSawFury = false;
	for (int32 Seed = 1; Seed <= 40 && !(bSawExpose && bSawFury); ++Seed)
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(8), SimGeo::Tiles(3));
		State.SeedRng(Seed);
		const int32 Evoker = ClassTestPlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(0, 1));
		// The Berserker stands beside the brute, off the Evoker's line of fire (collision combat: a body in the way takes the bolt).
		const int32 Berserker = ClassTestPlace(*this, Content, State, TEXT("berserker_warrior"), ESimTeam::Party, FIntPoint(4, 0));
		const int32 Brute = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(4, 1));
		if (Evoker == INDEX_NONE || Berserker == INDEX_NONE || Brute == INDEX_NONE)
		{
			return false;
		}
		ClassTestSetHP(State, Brute, 500, 500);

		if (!bSawExpose)
		{
			ClassTestGiveTurn(State, Evoker);
			FSimUnit* E = State.FindUnit(Evoker);
			E->ResourceCurrent = 6;
			E->Hand = { FName(TEXT("firebolt")) };
			const FSimCardDef* Card = Content.FindCard(FName(TEXT("firebolt")));
			if (!Card)
			{
				AddError(TEXT("Missing card 'firebolt'"));
				return false;
			}
			TArray<FSimEvent> Events;
			TArray<FSimDecision> Decisions;
			ClassTestApply(State, Content, FSimCommand::MakePlayCard(Evoker, Card->Id, Brute), Events, Decisions, ClassTestPassAll);
			const FSimEvent* Roll = ClassTestFind(Events, ESimEventType::AttackRolled, Evoker);
			const FSimStatusInstance* Exposed = State.FindUnit(Brute)->FindStatus(ESimStatus::Exposed);
			if (Roll && Roll->bHit)
			{
				TestTrue(TEXT("An Evoker spell that hits exposes"), Exposed && Exposed->SourceId == Evoker && Exposed->Duration == SimFormulas::ExposedDuration);
				bSawExpose = true;
			}
			else
			{
				TestNull(TEXT("A miss doesn't expose"), Exposed);
			}
		}

		if (!bSawFury)
		{
			FSimUnit* Target = State.FindUnit(Brute);
			Target->Statuses.Reset();
			AddStatus(State, Brute, ESimStatus::Exposed, Evoker);
			ClassTestGiveTurn(State, Berserker);
			State.FindUnit(Berserker)->ResourceCurrent = 0;
			TArray<FSimEvent> Events;
			TArray<FSimDecision> Decisions;
			ClassTestApply(State, Content, FSimCommand::MakeAttack(Berserker, Brute), Events, Decisions, ClassTestPassAll);
			const FSimEvent* Swing = ClassTestFind(Events, ESimEventType::AttackRolled, Berserker);
			const FSimEvent* Damaged = ClassTestFind(Events, ESimEventType::Damaged, Berserker);
			if (Swing && Swing->bHit && Damaged)
			{
				TestEqual(TEXT("Exposed: the hit ignores some Armor"), Damaged->Against,
					FMath::Max(0, State.FindUnit(Brute)->GetArmor() - SimFormulas::ExposedPiercing));
				const FSimUnit* Brs = State.FindUnit(Berserker);
				TestEqual(TEXT("Berserker hit on an exposed enemy: melee Fury plus the combo Fury"), Brs->ResourceCurrent,
					FMath::Min(Brs->ResourceMax, Brs->ResourceOnMeleeHit + SimFormulas::BerserkerComboFury));
				bSawFury = true;
			}
		}
	}
	TestTrue(TEXT("Saw an Evoker hit expose within 40 seeds"), bSawExpose);
	TestTrue(TEXT("Saw a Berserker hit on an exposed enemy within 40 seeds"), bSawFury);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimClassEnchanterDenialTest, "Adventuring.Sim.Classes.EnchanterDenial", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimClassEnchanterDenialTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ClassTestLoadContent(*this, Content))
	{
		return false;
	}
	auto Cast = [&](FSimState& State, int32 Caster, const TCHAR* CardId, int32 TargetId, TArray<FSimEvent>& Events)
	{
		ClassTestGiveTurn(State, Caster);
		FSimUnit* C = State.FindUnit(Caster);
		C->ResourceCurrent = C->ResourceMax;
		C->Hand = { FName(CardId) };
		TArray<FSimDecision> Decisions;
		return ClassTestApply(State, Content, FSimCommand::MakePlayCard(Caster, FName(CardId), TargetId), Events, Decisions, ClassTestPassAll);
	};

	// Sleep: a Standard enemy sleeps 3 turns and damage wakes it; a Boss shrugs it off.
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(8), SimGeo::Tiles(3));
		State.SeedRng(1);
		const int32 Enchanter = ClassTestPlace(*this, Content, State, TEXT("enchanter_magus"), ESimTeam::Party, FIntPoint(0, 1));
		const int32 Berserker = ClassTestPlace(*this, Content, State, TEXT("berserker_warrior"), ESimTeam::Party, FIntPoint(3, 1));
		const int32 Brute = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(4, 1));
		const int32 Captain = ClassTestPlace(*this, Content, State, TEXT("bandit_captain"), ESimTeam::Enemy, FIntPoint(6, 0));
		if (Enchanter == INDEX_NONE || Berserker == INDEX_NONE || Brute == INDEX_NONE || Captain == INDEX_NONE)
		{
			return false;
		}
		ClassTestSetHP(State, Brute, 500, 500);
		TArray<FSimEvent> Events;
		TestTrue(TEXT("Sleep played"), Cast(State, Enchanter, TEXT("sleep"), Brute, Events));
		const FSimStatusInstance* Asleep = State.FindUnit(Brute)->FindStatus(ESimStatus::Asleep);
		TestTrue(TEXT("The brute sleeps 2 turns"), Asleep && Asleep->Duration == 2);
		TestTrue(TEXT("A sleeper loses its turns and can't react"), State.FindUnit(Brute)->LosesTurns() && !State.FindUnit(Brute)->CanReact());
		Events.Reset();
		TestTrue(TEXT("Sleep played on the boss"), Cast(State, Enchanter, TEXT("sleep"), Captain, Events));
		TestFalse(TEXT("Bosses don't sleep"), State.FindUnit(Captain)->HasStatus(ESimStatus::Asleep));

		bool bWoke = false;
		for (int32 Try = 0; Try < 20 && !bWoke; ++Try)
		{
			ClassTestGiveTurn(State, Berserker);
			TArray<FSimEvent> SwingEvents;
			TArray<FSimDecision> Decisions;
			ClassTestApply(State, Content, FSimCommand::MakeAttack(Berserker, Brute), SwingEvents, Decisions, ClassTestPassAll);
			const FSimEvent* Damaged = ClassTestFind(SwingEvents, ESimEventType::Damaged, Berserker);
			if (Damaged)
			{
				TestFalse(TEXT("Damage wakes a sleeper"), State.FindUnit(Brute)->HasStatus(ESimStatus::Asleep));
				bWoke = true;
			}
		}
		TestTrue(TEXT("The Berserker landed a hit within 20 swings"), bWoke);
	}

	// Polymorph: 2 turns on a Standard enemy, 1 on an Elite, 2 (one round of two turns) on a Boss.
	struct FCase { const TCHAR* Unit; int32 Expected; };
	const FCase Cases[] = { { TEXT("orc_brute"), 2 }, { TEXT("ogre"), 1 }, { TEXT("bandit_captain"), 2 } };
	for (const FCase& Case : Cases)
	{
		bool bLanded = false;
		for (int32 Seed = 1; Seed <= 30 && !bLanded; ++Seed)
		{
			FSimState State;
			State.Grid.Init(SimGeo::Tiles(10), SimGeo::Tiles(5));
			State.SeedRng(Seed);
			const int32 Enchanter = ClassTestPlace(*this, Content, State, TEXT("enchanter_magus"), ESimTeam::Party, FIntPoint(0, 2));
			const int32 Foe = ClassTestPlace(*this, Content, State, Case.Unit, ESimTeam::Enemy, FIntPoint(5, 2));
			if (Enchanter == INDEX_NONE || Foe == INDEX_NONE)
			{
				return false;
			}
			TArray<FSimEvent> Events;
			Cast(State, Enchanter, TEXT("polymorph"), Foe, Events);
			const FSimEvent* Roll = ClassTestFind(Events, ESimEventType::AttackRolled, Enchanter);
			if (Roll && Roll->bHit)
			{
				const FSimStatusInstance* Poly = State.FindUnit(Foe)->FindStatus(ESimStatus::Polymorphed);
				TestTrue(FString::Printf(TEXT("Polymorph on %s lasts %d"), Case.Unit, Case.Expected), Poly && Poly->Duration == Case.Expected);
				bLanded = true;
			}
		}
		TestTrue(FString::Printf(TEXT("Polymorph landed on %s within 30 seeds"), Case.Unit), bLanded);
	}

	// Enervate: drains 2 and halves gains while Sapped.
	{
		bool bLanded = false;
		for (int32 Seed = 1; Seed <= 30 && !bLanded; ++Seed)
		{
			FSimState State;
			State.Grid.Init(SimGeo::Tiles(10), SimGeo::Tiles(5));
			State.SeedRng(Seed);
			const int32 Enchanter = ClassTestPlace(*this, Content, State, TEXT("enchanter_magus"), ESimTeam::Party, FIntPoint(0, 2));
			const int32 Brute = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(5, 2));
			if (Enchanter == INDEX_NONE || Brute == INDEX_NONE)
			{
				return false;
			}
			State.FindUnit(Brute)->ResourceCurrent = 5;
			TArray<FSimEvent> Events;
			Cast(State, Enchanter, TEXT("enervate"), Brute, Events);
			const FSimEvent* Roll = ClassTestFind(Events, ESimEventType::AttackRolled, Enchanter);
			if (Roll && Roll->bHit)
			{
				TestTrue(TEXT("Enervate saps"), State.FindUnit(Brute)->HasStatus(ESimStatus::Sapped));
				TestTrue(TEXT("Enervate drains 2"), Events.ContainsByPredicate([Brute](const FSimEvent& E)
					{ return E.Type == ESimEventType::ResourceChanged && E.SourceId == Brute && E.Value == -2; }));
				bLanded = true;
			}
		}
		TestTrue(TEXT("Enervate landed within 30 seeds"), bLanded);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimClassHasteAndAreaTest, "Adventuring.Sim.Classes.HasteAndArea", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimClassHasteAndAreaTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ClassTestLoadContent(*this, Content))
	{
		return false;
	}

	// Haste: the hasted ally's next turn has a second primary action and +2 movement.
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(8), SimGeo::Tiles(3));
		State.SeedRng(1);
		const int32 Enchanter = ClassTestPlace(*this, Content, State, TEXT("enchanter_magus"), ESimTeam::Party, FIntPoint(0, 1));
		const int32 Berserker = ClassTestPlace(*this, Content, State, TEXT("berserker_warrior"), ESimTeam::Party, FIntPoint(3, 1));
		const int32 Brute = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(4, 1));
		if (Enchanter == INDEX_NONE || Berserker == INDEX_NONE || Brute == INDEX_NONE)
		{
			return false;
		}
		ClassTestSetHP(State, Brute, 500, 500);
		ClassTestGiveTurn(State, Enchanter);
		FSimUnit* E = State.FindUnit(Enchanter);
		E->ResourceCurrent = E->ResourceMax;
		TestTrue(TEXT("Binding Weave grants Haste as a basic action"), E->BasicActions.Contains(FName(SimFormulas::HasteCardId)));
		TArray<FSimEvent> Events;
		TArray<FSimDecision> Decisions;
		FString HasteError;
		TestFalse(TEXT("An Enchanter can't Haste itself"), SimCards::ValidateTarget(State, Content, *E, *Content.FindCard(FName(SimFormulas::HasteCardId)), Enchanter, FSimPos::Unset(), HasteError));
		TestTrue(TEXT("Haste cast"), ClassTestApply(State, Content, FSimCommand::MakeBasicAction(Enchanter, FName(SimFormulas::HasteCardId), Berserker), Events, Decisions, ClassTestPassAll));
		const FSimStatusInstance* Hasted = State.FindUnit(Berserker)->FindStatus(ESimStatus::Hasted);
		TestTrue(TEXT("The Berserker is Hasted for 3 turns"), Hasted && Hasted->Duration == 3);
		TestTrue(TEXT("Haste uses the bonus action"), State.FindUnit(Enchanter)->Budget.bBonusUsed && !State.FindUnit(Enchanter)->Budget.bPrimaryUsed);

		TestTrue(TEXT("The Enchanter ends its turn"), ClassTestApply(State, Content, FSimCommand::MakeEndTurn(Enchanter), Events, Decisions, ClassTestPassAll));
		const FSimUnit* B = State.FindUnit(Berserker);
		TestEqual(TEXT("Hasted turn: one extra primary"), B->Budget.ExtraPrimaries, 1);
		TestEqual(TEXT("Hasted turn: +2 movement"), B->Budget.MoveLeft, B->Stats.Speed + SimFormulas::HasteMoveBonus);
		TestTrue(TEXT("First attack"), ClassTestApply(State, Content, FSimCommand::MakeAttack(Berserker, Brute), Events, Decisions, ClassTestPassAll));
		TestFalse(TEXT("The first attack leaves the primary open"), State.FindUnit(Berserker)->Budget.bPrimaryUsed);
		TestTrue(TEXT("Second attack"), ClassTestApply(State, Content, FSimCommand::MakeAttack(Berserker, Brute), Events, Decisions, ClassTestPassAll));
		TestTrue(TEXT("The second attack spends it"), State.FindUnit(Berserker)->Budget.bPrimaryUsed);
		TestFalse(TEXT("No third attack"), ClassTestApply(State, Content, FSimCommand::MakeAttack(Berserker, Brute), Events, Decisions, ClassTestPassAll));
	}

	// Meteor: every enemy within 1 tile of the point takes damage, hit or miss.
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(10), SimGeo::Tiles(5));
		State.SeedRng(3);
		const int32 Evoker = ClassTestPlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(0, 2));
		const int32 A = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(6, 2));
		const int32 B = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(7, 2));
		if (Evoker == INDEX_NONE || A == INDEX_NONE || B == INDEX_NONE)
		{
			return false;
		}
		ClassTestSetHP(State, A, 500, 500);
		ClassTestSetHP(State, B, 500, 500);
		ClassTestGiveTurn(State, Evoker);
		FSimUnit* E = State.FindUnit(Evoker);
		E->ResourceCurrent = E->ResourceMax;
		// Meteor is Fireball's Legendary now (the old Meteor card is gone).
		FSimCardDef Meteor;
		TestTrue(TEXT("Fireball's Legendary"), SimCardGen::GenerateLegendary(Content, FName(TEXT("fireball")), TEXT("Meteor"), 50, Meteor) != INDEX_NONE);
		TArray<FSimEvent> Events;
		SimCards::Resolve(State, Content, Evoker, Meteor, INDEX_NONE, FSimPos(FIntPoint(6, 2)), Events, false);
		TestTrue(TEXT("Meteor damages the first brute"), State.FindUnit(A)->HP < 500);
		TestTrue(TEXT("Meteor damages the second brute"), State.FindUnit(B)->HP < 500);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimClassCharmSpikeTest, "Adventuring.Sim.Classes.CharmConfusionMindSpike", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimClassCharmSpikeTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ClassTestLoadContent(*this, Content))
	{
		return false;
	}

	// Charm and Confusion: at the start of its turn the unit picks its forced target, and the AI goes after it.
	for (int32 Mode = 0; Mode < 2; ++Mode)
	{
		const ESimStatus Status = Mode == 0 ? ESimStatus::Charmed : ESimStatus::Confused;
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(10), SimGeo::Tiles(3));
		State.SeedRng(1);
		const int32 Enchanter = ClassTestPlace(*this, Content, State, TEXT("enchanter_magus"), ESimTeam::Party, FIntPoint(0, 1));
		const int32 Brute = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(6, 1));
		const int32 Friend = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(7, 1));
		if (Enchanter == INDEX_NONE || Brute == INDEX_NONE || Friend == INDEX_NONE)
		{
			return false;
		}
		ClassTestGiveTurn(State, Enchanter);
		FSimStatusInstance Instance;
		Instance.Status = Status;
		Instance.Duration = 2;
		Instance.SourceId = Enchanter;
		State.FindUnit(Brute)->Statuses.Add(Instance);
		TArray<FSimEvent> Events;
		TArray<FSimDecision> Decisions;
		TestTrue(TEXT("The Enchanter ends its turn"), ClassTestApply(State, Content, FSimCommand::MakeEndTurn(Enchanter), Events, Decisions, ClassTestPassAll));
		const FSimUnit* B = State.FindUnit(Brute);
		TestTrue(TEXT("Forced turn"), B->Budget.bForcedTurn);
		if (Mode == 0)
		{
			TestEqual(TEXT("Charmed: goes after its nearest ally"), B->Budget.ForcedTargetId, Friend);
			FSimBasicAI AI;
			const FSimCommand Command = AI.ChooseCommand(State, Content, Brute);
			TestTrue(TEXT("Charmed: the AI attacks its ally"), Command.Type == ESimCommandType::Attack && Command.TargetId == Friend);
			TestTrue(TEXT("Charmed: the attack is legal"), ClassTestApply(State, Content, Command, Events, Decisions, ClassTestPassAll));
		}
		else
		{
			// Only its friend is within move + reach.
			TestEqual(TEXT("Confused: the only creature it can reach"), B->Budget.ForcedTargetId, Friend);
		}
	}

	// Mind Spike: discarded cards add d4s by level (Mana cost) and go to the discard pile.
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(8), SimGeo::Tiles(3));
		State.SeedRng(1);
		const int32 Enchanter = ClassTestPlace(*this, Content, State, TEXT("enchanter_magus"), ESimTeam::Party, FIntPoint(0, 1));
		const int32 Brute = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(4, 1));
		if (Enchanter == INDEX_NONE || Brute == INDEX_NONE)
		{
			return false;
		}
		ClassTestGiveTurn(State, Enchanter);
		FSimUnit* E = State.FindUnit(Enchanter);
		TestTrue(TEXT("Binding Weave grants Mind Spike"), E->BasicActions.Contains(FName(SimFormulas::MindSpikeCardId)));
		E->Hand = { FName(TEXT("sleep")), FName(TEXT("polymorph")), FName(TEXT("slow")) };
		FSimCommand Spike = FSimCommand::MakeBasicAction(Enchanter, FName(SimFormulas::MindSpikeCardId), Brute);
		Spike.Discards = { FName(TEXT("sleep")), FName(TEXT("polymorph")), FName(TEXT("slow")) };
		TArray<FSimEvent> Events;
		TArray<FSimDecision> Decisions;
		TestFalse(TEXT("At most 2 discards"), ClassTestApply(State, Content, Spike, Events, Decisions, ClassTestPassAll));
		Spike.Discards = { FName(TEXT("sleep")), FName(TEXT("polymorph")) };
		Events.Reset();
		TestTrue(TEXT("Mind Spike cast"), ClassTestApply(State, Content, Spike, Events, Decisions, ClassTestPassAll));
		int32 DiscardDice = 0;
		for (const FSimEvent& Event : Events)
		{
			DiscardDice += Event.Type == ESimEventType::CardDiscarded ? Event.Value : 0;
		}
		TestEqual(TEXT("Sleep (2) and Polymorph (3) add 5d4"), DiscardDice, 5);
		E = State.FindUnit(Enchanter);
		TestTrue(TEXT("Only Slow is left in hand"), E->Hand.Num() == 1 && E->Hand[0] == FName(TEXT("slow")));
		TestTrue(TEXT("The discards are in the discard pile"), E->DiscardPile.Contains(FName(TEXT("sleep"))) && E->DiscardPile.Contains(FName(TEXT("polymorph"))));
		TestTrue(TEXT("Mind Spike uses the primary action"), E->Budget.bPrimaryUsed);
		TestEqual(TEXT("Cantrip dice: 1 at 1"), SimFormulas::CantripDice(1), 1);
		TestEqual(TEXT("Cantrip dice: 3 at 11"), SimFormulas::CantripDice(11), 3);
		TestEqual(TEXT("Rarity bonus: Rare +4"), SimFormulas::MindSpikeRarityBonus(FName(TEXT("Rare"))), 4);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimClassEvokerStarterTest, "Adventuring.Sim.Classes.EvokerStarterSpells", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimClassEvokerStarterTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ClassTestLoadContent(*this, Content))
	{
		return false;
	}
	auto Setup = [&](FSimState& State, int32& Evoker, TArray<int32>& Brutes)
	{
		State.Grid.Init(SimGeo::Tiles(12), SimGeo::Tiles(3));
		State.SeedRng(2);
		Evoker = ClassTestPlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(0, 1));
		for (int32 X : { 5, 7, 9 })
		{
			const int32 Id = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(X, 1));
			ClassTestSetHP(State, Id, 500, 500);
			Brutes.Add(Id);
		}
		ClassTestGiveTurn(State, Evoker);
		FSimUnit* E = State.FindUnit(Evoker);
		E->ResourceCurrent = E->ResourceMax;
		return Evoker != INDEX_NONE && Brutes.Num() == 3 && !Brutes.Contains(INDEX_NONE);
	};
	auto CountEvents = [](const TArray<FSimEvent>& Events, ESimEventType Type, int32 SourceId)
	{
		int32 Count = 0;
		for (const FSimEvent& Event : Events)
		{
			Count += (Event.Type == Type && Event.SourceId == SourceId) ? 1 : 0;
		}
		return Count;
	};

	// Chain Lightning: the target, then a jump to each brute 2 tiles on: three attack rolls at level 1.
	{
		FSimState State;
		int32 Evoker = INDEX_NONE;
		TArray<int32> Brutes;
		if (!Setup(State, Evoker, Brutes))
		{
			return false;
		}
		State.FindUnit(Evoker)->Hand = { FName(TEXT("chain_lightning")) };
		TArray<FSimEvent> Events;
		TArray<FSimDecision> Decisions;
		// Aimed (collision combat): a bolt at the first brute's centre, then the jumps.
		TestTrue(TEXT("Chain Lightning played"), ClassTestApply(State, Content,
			FSimCommand::MakePlayCard(Evoker, FName(TEXT("chain_lightning")), INDEX_NONE, State.FindUnit(Brutes[0])->Position), Events, Decisions, ClassTestPassAll));
		const FSimEvent* Bolt = Events.FindByPredicate([](const FSimEvent& E) { return E.Type == ESimEventType::Traced && E.Trace == ESimTraceKind::Shot; });
		TestTrue(TEXT("The bolt is traced"), Bolt != nullptr);
		if (Bolt && Bolt->TargetId != INDEX_NONE)
		{
			TestEqual(TEXT("Chain Lightning: 2 jumps at level 1"), CountEvents(Events, ESimEventType::AttackRolled, Evoker), 3);
			TestEqual(TEXT("Each jump is traced"), Events.FilterByPredicate([](const FSimEvent& E) { return E.Type == ESimEventType::Traced && E.Trace == ESimTraceKind::Arc; }).Num(), 2);
		}
		else
		{
			TestEqual(TEXT("A bolt that strikes nothing doesn't chain"), CountEvents(Events, ESimEventType::AttackRolled, Evoker), 0);
		}
		TestEqual(TEXT("Chain jumps +1 at level 5"), SimFormulas::SpellLevelSteps(5), 1);
	}

	// Magic Missile: 2 missiles at level 1, all on the target while it stands.
	{
		FSimState State;
		int32 Evoker = INDEX_NONE;
		TArray<int32> Brutes;
		if (!Setup(State, Evoker, Brutes))
		{
			return false;
		}
		State.FindUnit(Evoker)->Hand = { FName(TEXT("magic_missile")) };
		TArray<FSimEvent> Events;
		TArray<FSimDecision> Decisions;
		TestTrue(TEXT("Magic Missile played"), ClassTestApply(State, Content, FSimCommand::MakePlayCard(Evoker, FName(TEXT("magic_missile")), Brutes[0]), Events, Decisions, ClassTestPassAll));
		int32 OnTarget = 0;
		for (const FSimEvent& Event : Events)
		{
			OnTarget += (Event.Type == ESimEventType::Damaged && Event.TargetId == Brutes[0]) ? 1 : 0;
		}
		TestEqual(TEXT("Magic Missile: 2 missiles on the target"), OnTarget, 2);
	}

	// Blizzard: every brute within 2 tiles of the point is Frostbitten and Slowed.
	{
		FSimState State;
		int32 Evoker = INDEX_NONE;
		TArray<int32> Brutes;
		if (!Setup(State, Evoker, Brutes))
		{
			return false;
		}
		State.FindUnit(Evoker)->Hand = { FName(TEXT("blizzard")) };
		TArray<FSimEvent> Events;
		TArray<FSimDecision> Decisions;
		TestTrue(TEXT("Blizzard played"), ClassTestApply(State, Content, FSimCommand::MakePlayCard(Evoker, FName(TEXT("blizzard")), INDEX_NONE, FIntPoint(6, 1)), Events, Decisions, ClassTestPassAll));
		// A storm: 8 bursts of hail come down around where it settles; whoever a burst catches is Frostbitten and Slowed.
		const int32 Stones = Events.FilterByPredicate([](const FSimEvent& E) { return E.Type == ESimEventType::Traced && E.Trace == ESimTraceKind::Drop; }).Num();
		TestEqual(TEXT("Blizzard: 8 bursts of hail come down"), Stones, 8);
		bool bAnyCaught = false;
		bool bCaughtBoth = true;
		for (const int32 Brute : Brutes)
		{
			const FSimUnit* Unit = State.FindUnit(Brute);
			const bool bBitten = Unit->HasStatus(ESimStatus::Frostbitten);
			bAnyCaught |= bBitten;
			bCaughtBoth &= !bBitten || Unit->HasStatus(ESimStatus::Slowed) || !Unit->IsAlive();
		}
		TestTrue(TEXT("Blizzard: the storm catches a brute"), bAnyCaught);
		TestTrue(TEXT("Blizzard: whoever is caught is Frostbitten and Slowed"), bCaughtBoth);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimClassSorcererTest, "Adventuring.Sim.Classes.Sorcerer", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimClassSorcererTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ClassTestLoadContent(*this, Content))
	{
		return false;
	}
	FSimState State;
	State.Grid.Init(SimGeo::Tiles(8), SimGeo::Tiles(3));
	State.SeedRng(1);
	const int32 Sorcerer = ClassTestPlace(*this, Content, State, TEXT("wild_sorcerer"), ESimTeam::Party, FIntPoint(0, 1));
	const int32 Brute = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(4, 1));
	if (Sorcerer == INDEX_NONE || Brute == INDEX_NONE)
	{
		return false;
	}
	State.FindUnit(Brute)->Stats.MaxHP = 500; // outlasts the test's Fireballs
	State.FindUnit(Brute)->HP = 500;
	FSimUnit* S = State.FindUnit(Sorcerer);
	TestEqual(TEXT("Wild Magic path"), S->Path, ESimPath::WildMagic);
	TestTrue(TEXT("The pool holds Enchanter and Evoker spells"), S->Deck.Contains(FName(TEXT("sleep"))) && S->Deck.Contains(FName(TEXT("fireball"))));
	TestEqual(TEXT("2 copies of a common spell"), S->Deck.FilterByPredicate([](const FName& Id) { return Id == FName(TEXT("fireball")); }).Num(), 2);
	TestFalse(TEXT("No path cards in the pool"), S->Deck.Contains(FName(TEXT("mind_spike"))) || S->Deck.Contains(FName(TEXT("haste"))));
	TestTrue(TEXT("Chaotic Bolt is its cantrip"), S->BasicActions.Contains(FName(SimFormulas::ChaoticBoltCardId)));
	TestEqual(TEXT("Legendary needs Luck +2"), SimFormulas::WildMagicCopies(FName(TEXT("Legendary")), 1), 0);
	TestEqual(TEXT("Rare at Luck +3"), SimFormulas::WildMagicCopies(FName(TEXT("Rare")), 3), 2);

	// Spells cost it nothing.
	ClassTestGiveTurn(State, Sorcerer);
	S = State.FindUnit(Sorcerer);
	S->Hand = { FName(TEXT("fireball")) };
	TArray<FSimEvent> Events;
	TArray<FSimDecision> Decisions;
	TestTrue(TEXT("Fireball cast with no Mana"), ClassTestApply(State, Content, FSimCommand::MakePlayCard(Sorcerer, FName(TEXT("fireball")), INDEX_NONE, FIntPoint(4, 1)), Events, Decisions, ClassTestPassAll));
	TestFalse(TEXT("No resource change"), Events.ContainsByPredicate([Sorcerer](const FSimEvent& E) { return E.Type == ESimEventType::ResourceChanged && E.SourceId == Sorcerer; }));

	// Wild Surge: a card that arrived this turn surges; one held over from an earlier turn doesn't.
	S = State.FindUnit(Sorcerer);
	S->Budget = FSimTurnBudget();
	S->Hand = { FName(TEXT("fireball")) };
	S->FreshDraws = { FName(TEXT("fireball")) };
	Events.Reset();
	ClassTestApply(State, Content, FSimCommand::MakePlayCard(Sorcerer, FName(TEXT("fireball")), INDEX_NONE, FIntPoint(4, 1)), Events, Decisions, ClassTestPassAll);
	TestTrue(TEXT("A fresh card surges"), Events.ContainsByPredicate([](const FSimEvent& E) { return E.Type == ESimEventType::PathTriggered && E.Name == FName(TEXT("WildMagic")); }));
	S = State.FindUnit(Sorcerer);
	S->Budget = FSimTurnBudget();
	S->Hand = { FName(TEXT("fireball")) };
	S->FreshDraws.Reset();
	Events.Reset();
	ClassTestApply(State, Content, FSimCommand::MakePlayCard(Sorcerer, FName(TEXT("fireball")), INDEX_NONE, FIntPoint(4, 1)), Events, Decisions, ClassTestPassAll);
	TestFalse(TEXT("A held card doesn't"), Events.ContainsByPredicate([](const FSimEvent& E) { return E.Type == ESimEventType::PathTriggered && E.Name == FName(TEXT("WildMagic")); }));

	// Tempt Fate: discard two, manifest two (fresh), once a fight.
	S = State.FindUnit(Sorcerer);
	S->Budget = FSimTurnBudget();
	S->Hand = { FName(TEXT("sleep")), FName(TEXT("charm")), FName(TEXT("blink")) };
	S->FreshDraws.Reset();
	FSimCommand Tempt = FSimCommand::MakeBasicAction(Sorcerer, FName(SimFormulas::TemptFateCardId), Sorcerer);
	Tempt.Discards = { FName(TEXT("sleep")), FName(TEXT("charm")) };
	Events.Reset();
	TestTrue(TEXT("Tempt Fate"), ClassTestApply(State, Content, Tempt, Events, Decisions, ClassTestPassAll));
	S = State.FindUnit(Sorcerer);
	TestEqual(TEXT("Hand size kept"), S->Hand.Num(), 3);
	TestEqual(TEXT("Two fresh cards"), S->FreshDraws.Num(), 2);
	TestTrue(TEXT("Once a fight"), S->bTemptFateUsed);
	S->Budget = FSimTurnBudget();
	FSimCommand Again = FSimCommand::MakeBasicAction(Sorcerer, FName(SimFormulas::TemptFateCardId), Sorcerer);
	Again.Discards = { S->Hand[0] };
	TestFalse(TEXT("Not twice"), ClassTestApply(State, Content, Again, Events, Decisions, ClassTestPassAll));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimFaceCommandTest, "Adventuring.Sim.Movement.Face", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimFaceCommandTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ClassTestLoadContent(*this, Content))
	{
		return false;
	}
	FSimState State;
	State.Grid.Init(SimGeo::Tiles(8), SimGeo::Tiles(3));
	State.SeedRng(1);
	const int32 Hero = ClassTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(1, 1));
	const int32 Ally = ClassTestPlace(*this, Content, State, TEXT("mender_cleric"), ESimTeam::Party, FIntPoint(2, 1));
	const int32 Brute = ClassTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(6, 1));
	if (Hero == INDEX_NONE || Ally == INDEX_NONE || Brute == INDEX_NONE)
	{
		return false;
	}
	ClassTestGiveTurn(State, Hero);
	FSimUnit* H = State.FindUnit(Hero);
	H->Facing = FSimPos(1.0, 0.0);
	const double MoveBefore = H->Budget.MoveLeft;
	TArray<FSimEvent> Events;
	TArray<FSimDecision> Decisions;
	TestFalse(TEXT("Already facing east"), ClassTestApply(State, Content, FSimCommand::MakeFace(Hero, FIntPoint(5, 1)), Events, Decisions, ClassTestPassAll));
	TestTrue(TEXT("Turn to face north-west"), ClassTestApply(State, Content, FSimCommand::MakeFace(Hero, FIntPoint(0, 0)), Events, Decisions, ClassTestPassAll));
	H = State.FindUnit(Hero);
	TestTrue(TEXT("Facing north-west"), H->Facing == FSimPos(-1.0, -1.0).Normal());
	TestEqual(TEXT("Costs 1.5 m of movement"), H->Budget.MoveLeft, MoveBefore - SimFormulas::FaceMoveCost);
	H->Budget.MoveLeft = 0;
	TestFalse(TEXT("No movement, no turning"), ClassTestApply(State, Content, FSimCommand::MakeFace(Hero, FIntPoint(1, 2)), Events, Decisions, ClassTestPassAll));

	// Allies block movement now: the Guardian can't walk through the Mender in a 1-tile corridor... but it can go around.
	H->Budget.MoveLeft = 6;
	TestFalse(TEXT("Can't walk through an ally"), ClassTestApply(State, Content, FSimCommand::MakeMove(Hero, { FIntPoint(2, 1), FIntPoint(3, 1) }), Events, Decisions, ClassTestPassAll));
	TestTrue(TEXT("Around is fine"), ClassTestApply(State, Content, FSimCommand::MakeMove(Hero, { FIntPoint(2, 0), FIntPoint(3, 1) }), Events, Decisions, ClassTestPassAll));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
