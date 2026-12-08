// Adventuring - automation tests for the class roles rework (build steps 3 and 4): stacking rules, Redemption,
// Divine Boost, Foretell. Warding Prayer's use limit is in SimClassTests (Classes.WardingPrayer), Stand Fast in
// SimSubclassTests (Subclasses.StandFast).

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimCardDefs.h"
#include "SimCards.h"
#include "SimCombat.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimFormulas.h"
#include "SimGeo.h"
#include "SimState.h"
#include "SimTypes.h"
#include "SimUnit.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	bool ReworkLoadContent(FAutomationTestBase& Test, FSimContent& OutContent)
	{
		TArray<FString> Errors;
		const bool bLoaded = FSimContentLoader::LoadFromDirectory(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")), OutContent, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return bLoaded;
	}

	int32 ReworkPlace(FAutomationTestBase& Test, const FSimContent& Content, FSimState& State, const TCHAR* TemplateId,
		ESimTeam Team, const FIntPoint& At, int32 HP = 500)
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
			for (const FString& Error : Errors) { Test.AddError(Error); }
			return INDEX_NONE;
		}
		Unit.Team = Team;
		Unit.Position = At;
		Unit.Stats.MaxHP = 500;
		Unit.HP = HP;
		Unit.Hand.Reset();
		FString PlaceError;
		const int32 Id = State.AddUnit(Unit, PlaceError);
		if (Id == INDEX_NONE)
		{
			Test.AddError(PlaceError);
		}
		return Id;
	}

	/** Mid-combat, round 3: UnitId's turn is open and everyone has a fresh budget. */
	void ReworkGiveTurn(FSimState& State, int32 UnitId)
	{
		State.bCombatStarted = true;
		State.bCombatOver = false;
		State.Round = 3;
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
			Unit.TurnsTaken = 3;
		}
	}

	bool ReworkApply(FSimState& State, const FSimContent& Content, FSimCommand Command, TArray<FSimEvent>& OutEvents)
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
			Command.ReactionAnswers.Add(INDEX_NONE); // pass every reaction
		}
		return false;
	}

	int32 ReworkFindEvent(const TArray<FSimEvent>& Events, ESimEventType Type, FName Name = NAME_None, int32 TargetId = INDEX_NONE)
	{
		return Events.IndexOfByPredicate([&](const FSimEvent& Event)
		{
			return Event.Type == Type && (Name.IsNone() || Event.Name == Name) && (TargetId == INDEX_NONE || Event.TargetId == TargetId);
		});
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimReworkStackingTest, "Adventuring.Sim.Rework.StackingRules", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimReworkStackingTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ReworkLoadContent(*this, Content)) { return false; }

	// One Taunt at a time: the newest replaces the old, source and duration.
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(6), SimGeo::Tiles(3));
		const int32 Guardian = ReworkPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(1, 1));
		const int32 Warlord = ReworkPlace(*this, Content, State, TEXT("warlord_warrior"), ESimTeam::Party, FIntPoint(3, 1));
		const int32 Brute = ReworkPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(2, 1));
		const FSimCardDef* Roar = Content.FindCard(FName(TEXT("taunting_shout")));
		if (!Roar || Brute == INDEX_NONE) { AddError(TEXT("missing taunting_shout")); return false; }
		ReworkGiveTurn(State, Guardian);
		TArray<FSimEvent> Events;
		SimCards::Resolve(State, Content, Guardian, *Roar, Guardian, FSimPos::Unset(), Events, false);
		FSimStatusInstance* Taunt = State.FindUnit(Brute)->Statuses.FindByPredicate([](const FSimStatusInstance& S) { return S.Status == ESimStatus::Taunted; });
		if (!TestNotNull(TEXT("Taunted by the Guardian"), Taunt)) { return false; }
		Taunt->Duration = 3;
		SimCards::Resolve(State, Content, Warlord, *Roar, Warlord, FSimPos::Unset(), Events, false);
		int32 Taunts = 0;
		for (const FSimStatusInstance& S : State.FindUnit(Brute)->Statuses) { Taunts += S.Status == ESimStatus::Taunted ? 1 : 0; }
		const FSimStatusInstance* Now = State.FindUnit(Brute)->FindStatus(ESimStatus::Taunted);
		TestEqual(TEXT("One taunt"), Taunts, 1);
		TestTrue(TEXT("The newest taunter holds it"), Now && Now->SourceId == Warlord);
		TestTrue(TEXT("With the newest duration, not the longer old one"), Now && Now->Duration == 1);
	}

	// Guard from several sources shares one cap: the largest single grant. Aegis then Brace leaves max(Aegis, Brace),
	// not the sum; a bigger grant later raises the cap.
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(6), SimGeo::Tiles(3));
		State.SeedRng(7);
		const int32 Cleric = ReworkPlace(*this, Content, State, TEXT("zealot_cleric"), ESimTeam::Party, FIntPoint(1, 1));
		const int32 Ally = ReworkPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(2, 1));
		ReworkPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(3, 1));
		const FSimCardDef* Aegis = Content.FindCard(FName(TEXT("aegis")));
		if (!Aegis) { AddError(TEXT("missing aegis")); return false; }
		ReworkGiveTurn(State, Ally);
		TArray<FSimEvent> Events;
		SimCards::Resolve(State, Content, Cleric, *Aegis, Ally, FSimPos::Unset(), Events, false);
		const int32 FromAegis = State.FindUnit(Ally)->Guard;
		TestTrue(TEXT("Aegis grants Guard"), FromAegis > 0);
		const int32 Brace = SimFormulas::BraceGuard(State.FindUnit(Ally)->Stats.Proficiency);
		TestTrue(TEXT("Brace"), ReworkApply(State, Content, FSimCommand::MakeBrace(Ally), Events));
		TestEqual(TEXT("Two sources: the larger grant, not the sum"), State.FindUnit(Ally)->Guard, FMath::Max(FromAegis, Brace));
		TestEqual(TEXT("Cap is the largest grant"), State.FindUnit(Ally)->GuardCap, FMath::Max(FromAegis, Brace));

		// Worn down, a smaller grant tops back up to the cap only.
		FSimUnit* Worn = State.FindUnit(Ally);
		Worn->Guard = 1;
		SimCards::Resolve(State, Content, Cleric, *Aegis, Ally, FSimPos::Unset(), Events, false);
		TestTrue(TEXT("Never above the cap"), State.FindUnit(Ally)->Guard <= State.FindUnit(Ally)->GuardCap);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimReworkRedemptionTest, "Adventuring.Sim.Rework.Redemption", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimReworkRedemptionTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ReworkLoadContent(*this, Content)) { return false; }
	const FName MendingWord(SimFormulas::MendingWordCardId);

	// Downed this round (mode 0) or last round (mode 1): Mending Word brings the ally back. Two rounds ago (mode 2): too late.
	// Mode 3: a Zealot can't redeem (Cure Wounds on a downed ally is refused).
	for (int32 Mode = 0; Mode < 4; ++Mode)
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(6), SimGeo::Tiles(3));
		State.SeedRng(3);
		const bool bZealot = Mode == 3;
		const int32 Healer = ReworkPlace(*this, Content, State, bZealot ? TEXT("zealot_cleric") : TEXT("mender_cleric"), ESimTeam::Party, FIntPoint(1, 1));
		const int32 Ally = ReworkPlace(*this, Content, State, TEXT("assassin_rogue"), ESimTeam::Party, FIntPoint(2, 1));
		ReworkPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(5, 2));
		ReworkGiveTurn(State, Healer);
		FSimUnit* Down = State.FindUnit(Ally);
		Down->HP = 0;
		Down->DownedRound = State.Round - (Mode == 0 ? 0 : (Mode == 1 ? 1 : 2));
		FSimUnit* H = State.FindUnit(Healer);
		H->ResourceCurrent = 6;
		H->Hand = { FName(TEXT("cure_wounds")) };

		TArray<FSimEvent> Events;
		const FSimCommand Command = bZealot ? FSimCommand::MakePlayCard(Healer, FName(TEXT("cure_wounds")), Ally)
			: FSimCommand::MakeBasicAction(Healer, MendingWord, Ally);
		const bool bApplied = ReworkApply(State, Content, Command, Events);
		if (Mode <= 1)
		{
			TestTrue(FString::Printf(TEXT("Redemption accepted (mode %d)"), Mode), bApplied);
			TestTrue(TEXT("The ally is back up"), State.FindUnit(Ally)->IsAlive());
			TestTrue(TEXT("Redemption event"), ReworkFindEvent(Events, ESimEventType::PathTriggered, FName(TEXT("Redemption")), Ally) != INDEX_NONE);
			TestEqual(TEXT("Downed round cleared"), State.FindUnit(Ally)->DownedRound, 0);
		}
		else
		{
			TestFalse(FString::Printf(TEXT("No redemption (mode %d)"), Mode), bApplied);
			TestFalse(TEXT("The ally stays down"), State.FindUnit(Ally)->IsAlive());
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimReworkDivineBoostTest, "Adventuring.Sim.Rework.DivineBoost", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimReworkDivineBoostTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ReworkLoadContent(*this, Content)) { return false; }
	TestEqual(TEXT("Uses at L1"), SimFormulas::DivineBoostUses(1), 1);
	TestEqual(TEXT("Uses at L5"), SimFormulas::DivineBoostUses(5), 2);
	TestEqual(TEXT("Uses at L11"), SimFormulas::DivineBoostUses(11), 3);
	TestEqual(TEXT("Uses at L17"), SimFormulas::DivineBoostUses(17), 4);
	const FSimCardDef* Cure = Content.FindCard(FName(TEXT("cure_wounds")));
	if (!Cure) { AddError(TEXT("missing cure_wounds")); return false; }

	FSimState State;
	State.Grid.Init(SimGeo::Tiles(6), SimGeo::Tiles(3));
	State.SeedRng(11);
	const int32 Mender = ReworkPlace(*this, Content, State, TEXT("mender_cleric"), ESimTeam::Party, FIntPoint(1, 1));
	const int32 Hurt = ReworkPlace(*this, Content, State, TEXT("assassin_rogue"), ESimTeam::Party, FIntPoint(2, 1), 1);
	const int32 Fine = ReworkPlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(1, 2));
	ReworkPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(5, 2)); // the fight isn't over
	ReworkGiveTurn(State, Mender);
	State.FindUnit(Mender)->DivineBoostsLeft = 1;
	const FName Boost(TEXT("DivineBoost"));

	// A full-HP target doesn't take the boost.
	TArray<FSimEvent> Events;
	SimCards::Resolve(State, Content, Mender, *Cure, Fine, FSimPos::Unset(), Events, false);
	TestEqual(TEXT("No boost on a healthy ally"), ReworkFindEvent(Events, ESimEventType::PathTriggered, Boost), INDEX_NONE);
	TestEqual(TEXT("Use kept"), State.FindUnit(Mender)->DivineBoostsLeft, 1);

	// A badly hurt one does: the heal's range (2-16 + the Mender's heal steps) rolls twice, and the use is spent.
	Events.Reset();
	SimCards::Resolve(State, Content, Mender, *Cure, Hurt, FSimPos::Unset(), Events, false);
	const int32 BoostAt = ReworkFindEvent(Events, ESimEventType::PathTriggered, Boost);
	if (TestTrue(TEXT("Boosted"), BoostAt != INDEX_NONE))
	{
		// The event carries the extra roll's average: (2 + Mender steps) x 4.5.
		TestEqual(TEXT("Doubles the heal's range"), Events[BoostAt].Value, SimRange::Whole((2 + SimFormulas::MenderHealDice(1)) * 4.5));
	}
	TestEqual(TEXT("Use spent"), State.FindUnit(Mender)->DivineBoostsLeft, 0);
	const int32 Healed = ReworkFindEvent(Events, ESimEventType::Healed);
	const int32 MinBoosted = 2 * (2 + SimFormulas::MenderHealDice(1)) + State.FindUnit(Mender)->Attributes.Modifier(ESimAttribute::Spirit);
	TestTrue(TEXT("At least the boosted minimum"), Healed != INDEX_NONE && Events[Healed].Value >= MinBoosted);

	// No uses left: no boost.
	State.FindUnit(Hurt)->HP = 1;
	Events.Reset();
	SimCards::Resolve(State, Content, Mender, *Cure, Hurt, FSimPos::Unset(), Events, false);
	TestEqual(TEXT("Out of uses"), ReworkFindEvent(Events, ESimEventType::PathTriggered, Boost), INDEX_NONE);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimReworkForetellTest, "Adventuring.Sim.Rework.Foretell", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimReworkForetellTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ReworkLoadContent(*this, Content)) { return false; }
	const FName Foretell(SimFormulas::ForetellCardId);
	const FName Cure(TEXT("cure_wounds"));

	bool bFired = false;
	for (uint64 Seed = 1; Seed < 200 && !bFired; ++Seed)
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(6), SimGeo::Tiles(3));
		State.SeedRng(Seed);
		const int32 Oracle = ReworkPlace(*this, Content, State, TEXT("oracle_cleric"), ESimTeam::Party, FIntPoint(4, 1));
		const int32 Ally = ReworkPlace(*this, Content, State, TEXT("assassin_rogue"), ESimTeam::Party, FIntPoint(2, 1));
		const int32 Brute = ReworkPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(1, 1));
		ReworkGiveTurn(State, Oracle);
		FSimUnit* O = State.FindUnit(Oracle);
		O->ResourceCurrent = 6;
		O->Hand = { Cure, FName(TEXT("healing_circle")) };

		// Bank Cure Wounds: paid now, out of the hand, the primary used. L1 holds one.
		TArray<FSimEvent> Events;
		FSimCommand Bank = FSimCommand::MakeBasicAction(Oracle, Foretell, Oracle);
		Bank.Discards.Add(Cure);
		if (!TestTrue(TEXT("Foretell accepted"), ReworkApply(State, Content, Bank, Events))) { return false; }
		O = State.FindUnit(Oracle);
		TestEqual(TEXT("One heal banked"), O->Foretold.Num(), 1);
		TestFalse(TEXT("Out of the hand"), O->Hand.Contains(Cure));
		TestEqual(TEXT("Paid on banking"), O->ResourceCurrent, 6 - Content.FindCard(Cure)->Cost);
		TestTrue(TEXT("A primary action"), O->Budget.bPrimaryUsed);
		FString Why;
		TestTrue(TEXT("L1 banks a second (batch 5)"), SimCombat::CanForetell(*O, *Content.FindCard(FName(TEXT("healing_circle"))), Why));
		TestEqual(TEXT("Two from L1"), SimFormulas::ForetellMax(1), 2);
		FSimUnit Full = *O;
		const FSimForetoldHeal Second = Full.Foretold[0];
		Full.Foretold.Add(Second);
		TestFalse(TEXT("Not a third"), SimCombat::CanForetell(Full, *Content.FindCard(FName(TEXT("healing_circle"))), Why));

		// The brute's hit would drop the ally on 1 HP: the banked heal fires first, without the reaction.
		ReworkGiveTurn(State, Brute);
		State.FindUnit(Ally)->HP = 1;
		Events.Reset();
		ReworkApply(State, Content, FSimCommand::MakeAttack(Brute, Ally), Events);
		const int32 Fired = ReworkFindEvent(Events, ESimEventType::PathTriggered, FName(TEXT("Foretell")), Ally);
		const int32 Struck = ReworkFindEvent(Events, ESimEventType::Damaged, NAME_None, Ally);
		if (Struck == INDEX_NONE)
		{
			TestEqual(TEXT("A miss fires nothing"), Fired, INDEX_NONE);
			continue;
		}
		bFired = true;
		if (!TestTrue(TEXT("Foretell fired"), Fired != INDEX_NONE)) { break; }
		TestTrue(TEXT("Before the blow lands"), Fired < Struck);
		const int32 Healed = ReworkFindEvent(Events, ESimEventType::Healed, NAME_None, Ally);
		const FSimUnit* Seer = State.FindUnit(Oracle);
		const int32 Floor = 2 + Seer->Attributes.Modifier(ESimAttribute::Spirit) + Seer->Attributes.Modifier(ESimAttribute::Luck);
		TestTrue(TEXT("Heals 2d8 + Spirit + Luck"), Healed != INDEX_NONE && Healed < Struck && Events[Fired].Value >= Floor);
		TestEqual(TEXT("Spent"), Seer->Foretold.Num(), 0);
		TestFalse(TEXT("No reaction used"), Seer->Budget.bReactionUsed);
	}
	TestTrue(TEXT("Some seed lands the blow"), bFired);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimReworkKineticMomentumTest, "Adventuring.Sim.Rework.KineticMomentum", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimReworkKineticMomentumTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ReworkLoadContent(*this, Content)) { return false; }
	const FSimCardDef* Fling = Content.FindCard(FName(TEXT("fling")));
	if (!Fling) { AddError(TEXT("missing fling")); return false; }

	// Fling throws 4 m (Esper draft). Mode 0: a second enemy 1 tile behind the first: it moves 0, both take 3d6 Force.
	// Mode 1: a wall 2 tiles behind: it moves 1, takes 2d6, nobody else is hurt. Mode 2: open ground: no momentum.
	// Mode 3: an Evoker flings the same way: no Kinetic Momentum.
	for (int32 Mode = 0; Mode < 4; ++Mode)
	{
		FSimState State;
		FString MapError;
		FSimGrid::FromAscii({ TEXT("........"), Mode == 1 ? TEXT("....#...") : TEXT("........"), TEXT("........") }, State.Grid, MapError);
		State.SeedRng(5);
		const int32 Caster = ReworkPlace(*this, Content, State, Mode == 3 ? TEXT("evoker_magus") : TEXT("esper_magus"), ESimTeam::Party, FIntPoint(1, 1));
		const int32 Thrown = ReworkPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(2, 1));
		const int32 Behind = ReworkPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, Mode == 0 || Mode == 3 ? FIntPoint(3, 1) : FIntPoint(7, 2));
		ReworkGiveTurn(State, Caster);
		const int32 ThrownHP = State.FindUnit(Thrown)->HP;
		const int32 BehindHP = State.FindUnit(Behind)->HP;
		TArray<FSimEvent> Events;
		SimCards::Resolve(State, Content, Caster, *Fling, Thrown, FSimPos::Unset(), Events, false);
		const int32 Slam = ReworkFindEvent(Events, ESimEventType::PathTriggered, FName(TEXT("KineticMomentum")));
		if (Mode == 0)
		{
			if (!TestTrue(TEXT("Collision triggers Kinetic Momentum"), Slam != INDEX_NONE)) { continue; }
			TestEqual(TEXT("2 tiles short (a 4 m throw)"), Events[Slam].Value, 2);
			TestTrue(TEXT("It only closes the gap to the one behind"), FMath::Abs(SimGeo::Gap(*State.FindUnit(Thrown), *State.FindUnit(Behind))) < 0.06
				&& State.FindUnit(Thrown)->Position.X - FSimPos(FIntPoint(2, 1)).X < 1.0);
			TestTrue(TEXT("The thrown one is hurt"), State.FindUnit(Thrown)->HP < ThrownHP);
			TestTrue(TEXT("So is the one it hit"), State.FindUnit(Behind)->HP < BehindHP);
		}
		else if (Mode == 1)
		{
			if (!TestTrue(TEXT("A wall triggers it"), Slam != INDEX_NONE)) { continue; }
			TestEqual(TEXT("1 tile short (a 4 m throw)"), Events[Slam].Value, 1);
			TestTrue(TEXT("Slides to the wall"), FMath::IsNearlyEqual(State.FindUnit(Thrown)->Position.X, 6.0 - State.FindUnit(Thrown)->Radius, 0.06));
			TestTrue(TEXT("Hurt by the wall"), State.FindUnit(Thrown)->HP < ThrownHP);
			TestEqual(TEXT("Nobody else"), State.FindUnit(Behind)->HP, BehindHP);
		}
		else if (Mode == 2)
		{
			TestEqual(TEXT("Open ground: no momentum"), Slam, INDEX_NONE);
			TestTrue(TEXT("Flung 4 m"), FMath::IsNearlyEqual(State.FindUnit(Thrown)->Position.X, FSimPos(FIntPoint(2, 1)).X + 4.0, 0.06));
			const int32 Lost = ThrownHP - State.FindUnit(Thrown)->HP;
			TestTrue(TEXT("Only Fling's own 1-6"), Lost >= 1 && Lost <= 6);
		}
		else
		{
			// Fling deals its own collision damage for anyone (Sam, 2026-12-02); only the Esper's extra is missing.
			TestEqual(TEXT("Not an Esper: no momentum"), Slam, INDEX_NONE);
			TestTrue(TEXT("Fling's own slam still hurts both"), State.FindUnit(Thrown)->HP < ThrownHP && State.FindUnit(Behind)->HP < BehindHP);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimReworkHurlTest, "Adventuring.Sim.Rework.Hurl", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimReworkHurlTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ReworkLoadContent(*this, Content)) { return false; }
	const FName Hurl(SimFormulas::HurlCardId);
	TestEqual(TEXT("Hurl dice at L1"), SimFormulas::CantripDice(1), 1);
	TestEqual(TEXT("Hurl dice at L5"), SimFormulas::CantripDice(5), 2);
	TestEqual(TEXT("Hurl dice at L11"), SimFormulas::CantripDice(11), 3);
	const FSimCardDef* Card = Content.FindCard(Hurl);
	if (!TestNotNull(TEXT("hurl card"), Card)) { return false; }
	TestTrue(TEXT("Force damage"), Card->Tags.Contains(FName(TEXT("Force"))));
	TestEqual(TEXT("Within 7.5 m"), Card->Range, 7.5);

	bool bHit = false;
	for (uint64 Seed = 1; Seed < 100 && !bHit; ++Seed)
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(10), SimGeo::Tiles(3));
		State.SeedRng(Seed);
		const int32 Esper = ReworkPlace(*this, Content, State, TEXT("esper_magus"), ESimTeam::Party, FIntPoint(1, 1));
		const int32 Brute = ReworkPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(5, 1));
		TestTrue(TEXT("The Esper's cantrip is Hurl"), State.FindUnit(Esper)->BasicActions.Contains(Hurl));
		ReworkGiveTurn(State, Esper);
		TArray<FSimEvent> Events;
		if (!TestTrue(TEXT("Hurl accepted"), ReworkApply(State, Content, FSimCommand::MakeBasicAction(Esper, Hurl, Brute), Events))) { return false; }
		const int32 Rolled = ReworkFindEvent(Events, ESimEventType::AttackRolled);
		if (Rolled == INDEX_NONE || !Events[Rolled].bHit)
		{
			TestTrue(FString::Printf(TEXT("A miss pushes nothing (at %s)"), *State.FindUnit(Brute)->Position.ToString()), State.FindUnit(Brute)->Position == FSimPos(FIntPoint(5, 1)));
			continue;
		}
		bHit = true;
		TestTrue(FString::Printf(TEXT("A hit pushes 1 tile (at %s)"), *State.FindUnit(Brute)->Position.ToString()), State.FindUnit(Brute)->Position == FSimPos(FIntPoint(6, 1)));
		TestTrue(TEXT("and deals damage"), ReworkFindEvent(Events, ESimEventType::Damaged, NAME_None, Brute) != INDEX_NONE);
		TestTrue(TEXT("Primary used"), State.FindUnit(Esper)->Budget.bPrimaryUsed);
	}
	TestTrue(TEXT("Some seed hits"), bHit);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimReworkSuddenGraceTest, "Adventuring.Sim.Rework.SuddenGrace", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimReworkSuddenGraceTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ReworkLoadContent(*this, Content)) { return false; }
	const FName Grace(SimFormulas::SuddenGraceCardId);
	bool bSawBoth = false;
	bool bSawSingle = false;
	for (uint64 Seed = 1; Seed < 60; ++Seed)
	{
		for (int32 Mode = 0; Mode < 2; ++Mode) // 0: heal the ally, 1: smite the enemy
		{
			FSimState State;
			State.Grid.Init(SimGeo::Tiles(8), SimGeo::Tiles(3));
			State.SeedRng(Seed);
			const int32 Godtouched = ReworkPlace(*this, Content, State, TEXT("godtouched_sorcerer"), ESimTeam::Party, FIntPoint(1, 1));
			const int32 Ally = ReworkPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(2, 1), 100);
			const int32 Brute = ReworkPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(4, 1));
			const FSimUnit* G = State.FindUnit(Godtouched);
			if (Seed == 1 && Mode == 0)
			{
				TestTrue(TEXT("Sudden Grace replaces Chaotic Bolt"), G->BasicActions.Contains(Grace) && !G->BasicActions.Contains(FName(SimFormulas::ChaoticBoltCardId)));
			}
			ReworkGiveTurn(State, Godtouched);
			const int32 AllyHP = State.FindUnit(Ally)->HP;
			const int32 BruteHP = State.FindUnit(Brute)->HP;
			TArray<FSimEvent> Events;
			const int32 Aim = Mode == 0 ? Ally : Brute;
			if (!TestTrue(TEXT("Sudden Grace accepted"), ReworkApply(State, Content, FSimCommand::MakeBasicAction(Godtouched, Grace, Aim), Events))) { return false; }
			const bool bBoth = ReworkFindEvent(Events, ESimEventType::PathTriggered, FName(TEXT("SuddenGrace"))) != INDEX_NONE;
			const bool bHealed = State.FindUnit(Ally)->HP > AllyHP;
			const bool bHurt = State.FindUnit(Brute)->HP < BruteHP;
			if (Mode == 0)
			{
				TestTrue(TEXT("Heals the ally"), bHealed);
			}
			else
			{
				TestTrue(TEXT("Smites the enemy"), bHurt);
				TestEqual(TEXT("Holy, no attack roll"), ReworkFindEvent(Events, ESimEventType::AttackRolled), INDEX_NONE);
			}
			TestEqual(TEXT("Both halves only on a 5 or 6"), bHealed && bHurt, bBoth);
			bSawBoth |= bBoth;
			bSawSingle |= !bBoth;
		}
	}
	TestTrue(TEXT("Some cast did both"), bSawBoth);
	TestTrue(TEXT("Some cast did one"), bSawSingle);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimReworkGodtouchedPoolTest, "Adventuring.Sim.Rework.GodtouchedPool", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimReworkGodtouchedPoolTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ReworkLoadContent(*this, Content)) { return false; }
	FSimState State;
	State.Grid.Init(SimGeo::Tiles(4), SimGeo::Tiles(2));
	const int32 Godtouched = ReworkPlace(*this, Content, State, TEXT("godtouched_sorcerer"), ESimTeam::Party, FIntPoint(0, 0));
	const int32 Wild = ReworkPlace(*this, Content, State, TEXT("wild_sorcerer"), ESimTeam::Party, FIntPoint(1, 0));
	if (Godtouched == INDEX_NONE || Wild == INDEX_NONE) { return false; }
	const FSimUnit& G = *State.FindUnit(Godtouched);
	const FSimUnit& W = *State.FindUnit(Wild);
	TestTrue(TEXT("Godtouched draws a deck"), G.Deck.Num() > 0);
	const FSimUnitTemplate* Mender = Content.FindUnit(FName(TEXT("mender_cleric")));
	bool bAllCleric = true;
	bool bMenderCard = false;
	bool bWeaponAttack = false;
	for (const FName CardId : G.Deck)
	{
		const FSimCardDef* Card = Content.FindCard(CardId);
		bAllCleric &= Card && Card->Pool == FName(TEXT("cleric"));
		bMenderCard |= Mender && Mender->DeckSwaps.Contains(CardId);
		bWeaponAttack |= Card && Card->IsAttack() && !Card->Tags.Contains(FName(TEXT("Spell")));
	}
	TestTrue(TEXT("Only Cleric cards"), bAllCleric);
	// Deck pass (Sam 2026-12-02): the Mender's cards are in the Godtouched pool too; weapon attacks stay out with a focus.
	TestTrue(TEXT("The Mender's cards are in"), bMenderCard);
	TestFalse(TEXT("No weapon attacks: it stays a caster"), bWeaponAttack);
	TestTrue(TEXT("Cure Wounds is in"), G.Deck.Contains(FName(TEXT("cure_wounds"))));
	bool bAllMagus = true;
	for (const FName CardId : W.Deck)
	{
		const FSimCardDef* Card = Content.FindCard(CardId);
		bAllMagus &= Card && Card->Pool == FName(TEXT("magus"));
	}
	TestTrue(TEXT("The Wild Sorcerer keeps the Magus pool"), bAllMagus && W.Deck.Num() > 0);
	TestEqual(TEXT("Godtouched cards read Spirit"), G.CardAttribute, ESimAttribute::Spirit);
	TestEqual(TEXT("Wild cards read Wits"), W.CardAttribute, ESimAttribute::Wits);
	TestEqual(TEXT("Sorcerer features still read Luck"), G.GoverningAttribute, ESimAttribute::Luck);
	TestTrue(TEXT("Holy surges"), G.bHolySurge && !W.bHolySurge);
	// The written spreads (before racial bonuses).
	const FSimUnitTemplate* GT = Content.FindUnit(FName(TEXT("godtouched_sorcerer")));
	const FSimUnitTemplate* WT = Content.FindUnit(FName(TEXT("wild_sorcerer")));
	if (TestNotNull(TEXT("templates"), GT) && TestNotNull(TEXT("templates"), WT))
	{
		TestEqual(TEXT("Godtouched: Luck 15"), GT->Attributes.Get(ESimAttribute::Luck), 15);
		TestEqual(TEXT("Godtouched: Spirit 14"), GT->Attributes.Get(ESimAttribute::Spirit), 14);
		TestEqual(TEXT("Godtouched: Agility 12"), GT->Attributes.Get(ESimAttribute::Agility), 12);
		TestEqual(TEXT("Wild: Luck 15"), WT->Attributes.Get(ESimAttribute::Luck), 15);
		TestEqual(TEXT("Wild: Wits 14"), WT->Attributes.Get(ESimAttribute::Wits), 14);
		TestEqual(TEXT("Wild: Agility 12"), WT->Attributes.Get(ESimAttribute::Agility), 12);
	}

	// A Cleric heal card from the Godtouched adds Spirit, not Luck: Healing Circle's 1d8 + modifier on a full-HP-minus-100 ally.
	const FSimCardDef* Circle = Content.FindCard(FName(TEXT("healing_circle")));
	if (Circle)
	{
		FSimState Fight;
		Fight.Grid.Init(SimGeo::Tiles(4), SimGeo::Tiles(2));
		Fight.SeedRng(9);
		const int32 Caster = ReworkPlace(*this, Content, Fight, TEXT("godtouched_sorcerer"), ESimTeam::Party, FIntPoint(0, 0));
		const int32 Hurt = ReworkPlace(*this, Content, Fight, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(1, 0), 100);
		ReworkPlace(*this, Content, Fight, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(3, 1));
		ReworkGiveTurn(Fight, Caster);
		TArray<FSimEvent> Events;
		SimCards::Resolve(Fight, Content, Caster, *Circle, Caster, FSimPos::Unset(), Events, false);
		const int32 Healed = ReworkFindEvent(Events, ESimEventType::Healed, NAME_None, Hurt);
		const FSimUnit& C = *Fight.FindUnit(Caster);
		const int32 Spirit = C.Attributes.Modifier(ESimAttribute::Spirit);
		TestTrue(TEXT("Heals 1d8 + Spirit"), Healed != INDEX_NONE && Events[Healed].Value >= 1 + Spirit && Events[Healed].Value <= 8 + Spirit);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimReworkPremonitionTest, "Adventuring.Sim.Rework.Premonition", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimReworkPremonitionTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!ReworkLoadContent(*this, Content)) { return false; }
	// Premonition: the Oracle's only card advantage is +1 card in the opening hand (Sam, 2026-11-29); no per-turn draws.
	TestEqual(TEXT("Premonition is +1"), SimFormulas::PremonitionOpeningCards, 1);
	FSimState State;
	TArray<FString> Errors;
	const TArray<FName> Party = { FName(TEXT("guardian_warrior")), FName(TEXT("oracle_cleric")), FName(TEXT("mender_cleric")), FName(TEXT("evoker_magus")) };
	if (!FSimScenarioBuilder::Build(Content, FName(TEXT("bandit_ambush_l1")), 4, Party, State, Errors)) { AddError(TEXT("build")); return false; }
	TArray<FSimEvent> Events;
	SimCombat::StartCombat(State, Content, Events);
	for (const FSimUnit& Unit : State.Units)
	{
		if (Unit.TemplateId == FName(TEXT("oracle_cleric")))
		{
			TestEqual(TEXT("Oracle opening hand"), Unit.Hand.Num(), State.OpeningHandSize + 1);
		}
		else if (Unit.TemplateId == FName(TEXT("mender_cleric")))
		{
			TestEqual(TEXT("Mender opening hand"), Unit.Hand.Num(), State.OpeningHandSize);
		}
	}
	return true;
}

#endif

