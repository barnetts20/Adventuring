// Adventuring - automation tests for the deck rework for collision combat (Sam, 2026-12-02): the new statuses
// (Burning, Atrophy, Sundered, Blinded, Volatile), the distance ramp, per-missile and per-arrow targets, the
// two-target cards (Trick Shot, Disengaging Shot), per-card Rare and Legendary options, and Foretell's fallback reach.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimCardDefs.h"
#include "SimCardGen.h"
#include "SimCards.h"
#include "SimCombat.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimDelivery.h"
#include "SimFormulas.h"
#include "SimGrid.h"
#include "SimState.h"
#include "SimUnit.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	bool DeckReworkLoad(FAutomationTestBase& Test, FSimContent& OutContent)
	{
		TArray<FString> Errors;
		const bool bLoaded = FSimContentLoader::LoadFromDirectory(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")), OutContent, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return bLoaded;
	}

	int32 DeckReworkPlace(FAutomationTestBase& Test, const FSimContent& Content, FSimState& State, const TCHAR* TemplateId,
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

	void DeckReworkGiveTurn(FSimState& State, int32 UnitId)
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

	void DeckReworkAddStatus(FSimState& State, int32 UnitId, ESimStatus Status, int32 Duration, int32 SourceId, int32 Magnitude = 0)
	{
		FSimStatusInstance Instance;
		Instance.Status = Status;
		Instance.Duration = Duration;
		Instance.SourceId = SourceId;
		Instance.Magnitude = Magnitude;
		State.FindUnit(UnitId)->Statuses.Add(Instance);
	}

	/** Damage a unit took in Events (HP lost). */
	int32 DeckReworkDamageTo(const TArray<FSimEvent>& Events, int32 UnitId)
	{
		int32 Total = 0;
		for (const FSimEvent& Event : Events)
		{
			Total += Event.Type == ESimEventType::Damaged && Event.TargetId == UnitId ? Event.Value + Event.Absorbed : 0;
		}
		return Total;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckReworkStatusesTest, "Adventuring.Sim.DeckRework.Statuses", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckReworkStatusesTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!DeckReworkLoad(*this, Content)) { return false; }

	FSimState State;
	State.Grid.Init(SimGeo::Tiles(12), SimGeo::Tiles(3));
	State.SeedRng(3);
	const int32 Evoker = DeckReworkPlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(0, 1));
	const int32 Brute = DeckReworkPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(11, 1));
	if (Evoker == INDEX_NONE || Brute == INDEX_NONE) { return false; }

	// Sundered: Armor less its magnitude, never below 0.
	FSimUnit* Target = State.FindUnit(Brute);
	Target->Stats.Armor = 3;
	TestEqual(TEXT("Armor before"), Target->GetArmor(), 3);
	DeckReworkAddStatus(State, Brute, ESimStatus::Sundered, 2, Evoker, 2);
	TestEqual(TEXT("Sundered 2: 2 less Armor"), State.FindUnit(Brute)->GetArmor(), 1);
	State.FindUnit(Brute)->Statuses.Reset();
	DeckReworkAddStatus(State, Brute, ESimStatus::Sundered, 2, Evoker, 9);
	TestEqual(TEXT("Never below 0"), State.FindUnit(Brute)->GetArmor(), 0);
	State.FindUnit(Brute)->Statuses.Reset();

	// Blinded: 3 less aim (the default), or its magnitude; gentler than Dazzled's doubled error.
	const int32 Clear = SimDelivery::AimAccuracy(State, Content, *State.FindUnit(Evoker), 0);
	DeckReworkAddStatus(State, Evoker, ESimStatus::Blinded, 2, Brute);
	TestEqual(TEXT("Blinded: 3 less accuracy"), SimDelivery::AimAccuracy(State, Content, *State.FindUnit(Evoker), 0), Clear - SimFormulas::BlindedDefaultPenalty);
	TestTrue(TEXT("A wider aim"), SimDelivery::AimErrorRadians(Clear - 3, 1.0, false) > SimDelivery::AimErrorRadians(Clear, 1.0, false));
	TestTrue(TEXT("Gentler than Dazzled"), SimDelivery::AimErrorRadians(Clear - 3, 1.0, false) < SimDelivery::AimErrorRadians(Clear, 1.0, true));
	State.FindUnit(Evoker)->Statuses.Reset();

	// Burning and Atrophy tick at the start of the unit's turn, as Fire and Psychic, ignoring Armor.
	TArray<FSimEvent> Events;
	SimCombat::StartCombat(State, Content, Events);
	DeckReworkAddStatus(State, Brute, ESimStatus::Burning, 3, Evoker, 3);
	DeckReworkAddStatus(State, Brute, ESimStatus::Atrophy, 3, Evoker, 2);
	const int32 HPBefore = State.FindUnit(Brute)->HP;
	Events.Reset();
	FString Error;
	for (int32 Guard = 0; Guard < 10 && DeckReworkDamageTo(Events, Brute) == 0; ++Guard)
	{
		TArray<int32> Active;
		SimCombat::GetActiveUnits(State, Active);
		if (Active.Num() == 0) { break; }
		SimCombat::ApplyCommand(State, Content, FSimCommand::MakeEndTurn(Active[0]), Events, Error);
	}
	int32 Ticks = 0;
	for (const FSimEvent& Event : Events)
	{
		Ticks += Event.Type == ESimEventType::Damaged && Event.TargetId == Brute && Event.SourceId == Evoker ? 1 : 0;
	}
	TestEqual(TEXT("Burning and Atrophy each tick once"), Ticks, 2);
	TestTrue(TEXT("The brute lost HP to them"), State.FindUnit(Brute)->HP < HPBefore);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckReworkVolatileTest, "Adventuring.Sim.DeckRework.Volatile", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckReworkVolatileTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!DeckReworkLoad(*this, Content)) { return false; }
	const FSimCardDef* Missile = Content.FindCard(FName(TEXT("magic_missile")));
	if (!TestNotNull(TEXT("magic_missile"), Missile)) { return false; }

	// Pyre's mark: a Volatile unit that drops bursts, Fire to everyone within 3 m (the far one is clear).
	bool bBurst = false;
	for (uint64 Seed = 1; Seed < 40 && !bBurst; ++Seed)
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(12), SimGeo::Tiles(3));
		State.SeedRng(Seed);
		const int32 Evoker = DeckReworkPlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(0, 1));
		const int32 Pyre = DeckReworkPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(4, 1));
		const int32 Near = DeckReworkPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(5, 1));
		const int32 Far = DeckReworkPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(11, 1));
		DeckReworkGiveTurn(State, Evoker);
		State.FindUnit(Pyre)->HP = 1;
		DeckReworkAddStatus(State, Pyre, ESimStatus::Volatile, 3, Evoker, 6);
		TArray<FSimEvent> Events;
		SimCards::Resolve(State, Content, Evoker, *Missile, Pyre, FSimPos::Unset(), Events, false);
		if (State.FindUnit(Pyre)->IsAlive())
		{
			continue; // every missile slipped
		}
		bBurst = true;
		TestTrue(TEXT("The neighbour is caught in the burst"), DeckReworkDamageTo(Events, Near) > 0);
		TestEqual(TEXT("The far one is not"), DeckReworkDamageTo(Events, Far), 0);
	}
	TestTrue(TEXT("Some seed dropped it"), bBurst);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckReworkRampTest, "Adventuring.Sim.DeckRework.DistanceRamp", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckReworkRampTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!DeckReworkLoad(*this, Content)) { return false; }
	const FSimCardDef* Sniper = Content.FindCard(FName(TEXT("sniper_shot")));
	if (!TestNotNull(TEXT("sniper_shot"), Sniper)) { return false; }
	TestTrue(TEXT("Sniper Shot is cast (a ramping Bolt)"), Sniper->IsAimed());

	// A dead-steady copy, at a stunned target (no jink): the strike's share grows 4% a metre flown.
	FSimCardDef Steady = *Sniper;
	Steady.Delivery.Spread = 0.0;
	auto ShareAt = [&](int32 Tiles) -> int32
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(16), SimGeo::Tiles(3));
		State.SeedRng(7);
		const int32 Archer = DeckReworkPlace(*this, Content, State, TEXT("marksman_rogue"), ESimTeam::Party, FIntPoint(0, 1));
		const int32 Mark = DeckReworkPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(Tiles, 1));
		DeckReworkAddStatus(State, Mark, ESimStatus::Stunned, 1, Archer);
		FSimCastResult Cast;
		SimDelivery::Cast(State, Content, *State.FindUnit(Archer), Steady, State.FindUnit(Mark)->Position, State.CombatRng, Cast, Mark);
		return Cast.Strikes.Num() > 0 && Cast.Strikes[0].UnitId == Mark ? Cast.Strikes[0].DamagePercent : -1;
	};
	const int32 Near = ShareAt(2);
	const int32 Far = ShareAt(10);
	TestTrue(TEXT("Struck up close"), Near > 0);
	TestTrue(TEXT("Struck far off"), Far > 0);
	TestTrue(TEXT("Harder the farther it flew"), Far > Near);
	// 10 tiles = 15 m centre to centre, less the two radii: about 14 m flown, +42% (3% a metre since tuning round 1).
	TestTrue(TEXT("About +40% at ~14 m"), Far >= 138 && Far <= 148);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckReworkPicksTest, "Adventuring.Sim.DeckRework.MissilePicks", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckReworkPicksTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!DeckReworkLoad(*this, Content)) { return false; }
	const FName MissileId(TEXT("magic_missile"));
	const FSimCardDef* Missile = Content.FindCard(MissileId);
	if (!TestNotNull(TEXT("magic_missile"), Missile)) { return false; }
	TestTrue(TEXT("Picks an enemy per missile"), Missile->PickKind == ESimCardPick::Enemies);

	FSimState State;
	State.Grid.Init(SimGeo::Tiles(8), SimGeo::Tiles(4));
	State.SeedRng(11);
	const int32 Evoker = DeckReworkPlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(0, 1));
	const int32 Ally = DeckReworkPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(0, 3));
	const int32 A = DeckReworkPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(4, 0));
	const int32 B = DeckReworkPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(4, 3));
	if (Evoker == INDEX_NONE || Ally == INDEX_NONE || A == INDEX_NONE || B == INDEX_NONE) { return false; }
	DeckReworkGiveTurn(State, Evoker);
	// Stunned: no jink, so no missile slips.
	DeckReworkAddStatus(State, A, ESimStatus::Stunned, 2, Evoker);
	DeckReworkAddStatus(State, B, ESimStatus::Stunned, 2, Evoker);
	FSimUnit* Caster = State.FindUnit(Evoker);
	Caster->Hand = { MissileId };
	Caster->ResourceCurrent = 5;

	FString Error;
	TestFalse(TEXT("An ally is no missile pick"), SimCards::ValidatePicks(State, Content, *Caster, *Missile, A, { A, Ally }, Error));
	TestTrue(TEXT("Two at L1"), SimCards::MaxPicks(*Caster, *Missile) >= 2);

	TArray<FSimEvent> Events;
	const bool bPlayed = SimCombat::ApplyCommand(State, Content, FSimCommand::MakePlayCard(Evoker, MissileId, A, FSimPos::Unset(), { A, B }), Events, Error);
	if (!TestTrue(FString::Printf(TEXT("Played (%s)"), *Error), bPlayed)) { return false; }
	TestTrue(TEXT("First missile at A"), DeckReworkDamageTo(Events, A) > 0);
	TestTrue(TEXT("Second missile at B"), DeckReworkDamageTo(Events, B) > 0);
	TestEqual(TEXT("Picks don't outlive the command"), State.PendingPicks.Num(), 0);

	// Rapid Fire: 3 shots, the picks first, then the main target again.
	const FSimCardDef* Rapid = Content.FindCard(FName(TEXT("rapid_shot")));
	if (TestNotNull(TEXT("rapid_shot"), Rapid))
	{
		TestEqual(TEXT("Three shots"), Rapid->Shots, 3);
		TestTrue(TEXT("Picks an enemy per arrow"), Rapid->PickKind == ESimCardPick::Enemies);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckReworkTwoTargetTest, "Adventuring.Sim.DeckRework.TwoTargetCards", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckReworkTwoTargetTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!DeckReworkLoad(*this, Content)) { return false; }
	const FName TrickId(TEXT("trick_shot"));
	const FName LeapId(TEXT("disengaging_shot"));

	// Trick Shot: a hit Taunts the enemy toward the ally the archer picked.
	bool bTaunted = false;
	for (uint64 Seed = 1; Seed < 60 && !bTaunted; ++Seed)
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(8), SimGeo::Tiles(4));
		State.SeedRng(Seed);
		const int32 Archer = DeckReworkPlace(*this, Content, State, TEXT("marksman_rogue"), ESimTeam::Party, FIntPoint(0, 1));
		const int32 Tank = DeckReworkPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(2, 3));
		const int32 Brute = DeckReworkPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(4, 1));
		DeckReworkGiveTurn(State, Archer);
		FSimUnit* Shooter = State.FindUnit(Archer);
		Shooter->Hand = { TrickId };
		Shooter->ResourceCurrent = 5;
		TArray<FSimEvent> Events;
		FString Error;
		if (!TestTrue(TEXT("Trick Shot played"), SimCombat::ApplyCommand(State, Content,
			FSimCommand::MakePlayCard(Archer, TrickId, Brute, FSimPos::Unset(), { Tank }), Events, Error)))
		{
			AddError(Error);
			return false;
		}
		if (const FSimStatusInstance* Taunt = State.FindUnit(Brute)->FindStatus(ESimStatus::Taunted))
		{
			bTaunted = true;
			TestEqual(TEXT("Taunted toward the picked ally, not the archer"), Taunt->SourceId, Tank);
		}
	}
	TestTrue(TEXT("Some seed hit"), bTaunted);

	// Disengaging Shot: it needs a leap point, leaps there without provoking, and shoots from where it lands.
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(10), SimGeo::Tiles(4));
		State.SeedRng(4);
		const int32 Archer = DeckReworkPlace(*this, Content, State, TEXT("marksman_rogue"), ESimTeam::Party, FIntPoint(3, 1));
		const int32 Brute = DeckReworkPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(4, 1));
		DeckReworkGiveTurn(State, Archer);
		FSimUnit* Shooter = State.FindUnit(Archer);
		Shooter->Hand = { LeapId };
		Shooter->ResourceCurrent = 5;
		const FSimCardDef* Leap = Content.FindCard(LeapId);
		if (!TestNotNull(TEXT("disengaging_shot"), Leap)) { return false; }
		FString Error;
		TestFalse(TEXT("No leap point: refused"), SimCards::ValidateTarget(State, Content, *Shooter, *Leap, Brute, FSimPos::Unset(), Error));
		const FSimPos Landing = FSimPos(FIntPoint(0, 1));
		TArray<FSimEvent> Events;
		const bool bPlayed = SimCombat::ApplyCommand(State, Content, FSimCommand::MakePlayCard(Archer, LeapId, Brute, Landing), Events, Error);
		if (!TestTrue(FString::Printf(TEXT("Disengaging Shot played (%s)"), *Error), bPlayed)) { return false; }
		TestTrue(TEXT("Landed on the point"), SimGeo::Distance(State.FindUnit(Archer)->Position, Landing) < 0.01);
		int32 Opportunity = 0;
		int32 Shots = 0;
		for (const FSimEvent& Event : Events)
		{
			Opportunity += Event.Type == ESimEventType::OpportunityAttack ? 1 : 0;
			Shots += Event.Type == ESimEventType::AttackRolled && Event.SourceId == Archer ? 1 : 0;
		}
		TestEqual(TEXT("Leaving the brute's reach didn't provoke"), Opportunity, 0);
		TestTrue(TEXT("Then it shot"), Shots >= 1);

		// The AI finds a landing spot for each enemy, away from them.
		TArray<FSimCardTargetOption> Options;
		FSimState Fresh = State;
		Fresh.FindUnit(Archer)->Position = FSimPos(FIntPoint(3, 1));
		SimCards::ListTargets(Fresh, Content, *Fresh.FindUnit(Archer), *Leap, Options);
		TestTrue(TEXT("An option with a leap point"), Options.Num() > 0 && Options[0].Tile.IsSet() && Options[0].TargetId == Brute);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckReworkRarityTest, "Adventuring.Sim.DeckRework.CardRarityOptions", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckReworkRarityTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!DeckReworkLoad(*this, Content)) { return false; }
	const FName MissileId(TEXT("magic_missile"));
	const FSimAuthoredRarity* Authored = Content.AuthoredRarity.Find(MissileId);
	if (!TestNotNull(TEXT("Magic Missile has its own options"), Authored)) { return false; }
	TestEqual(TEXT("Two Rares of its own"), Authored->OwnRares, 2);
	TestTrue(TEXT("Shared Rares join them"), Authored->Rares.Num() > Authored->OwnRares);
	TestEqual(TEXT("Three Legendaries"), Authored->LegendaryKinds, 3);
	TestEqual(TEXT("Each Legendary on each Rare"), Authored->Legendaries.Num(), 3 * Authored->Bases());

	// Rares roll from the card's own options; each Legendary keeps the Rare it grew from, and all three turn up.
	TSet<FString> RareNames;
	TSet<FString> LegendNames;
	for (int32 Seed = 0; Seed < 60; ++Seed)
	{
		FSimCardDef Rare;
		if (!TestTrue(TEXT("Rare generated"), SimCardGen::Generate(Content, MissileId, 2, 50, Seed, Rare))) { return false; }
		TestEqual(TEXT("Uncommon and Rare lines"), Rare.TierLines.Num(), 2);
		const FString Name = Rare.TierLines.Num() > 1 ? Rare.TierLines[1].Modifier : FString();
		RareNames.Add(Name);
		TestTrue(TEXT("A Magic Missile Rare"), Authored->Rares.ContainsByPredicate([&Name](const FSimAuthoredTier& Tier) { return Tier.Name == Name; }));
		if (Name == TEXT("Splitting"))
		{
			TestTrue(TEXT("The Rare's mechanic is on the card"), Rare.Effects[0].bSplit);
		}
		TestTrue(TEXT("Named for it"), Rare.Name.StartsWith(Name));

		FSimCardDef Legend;
		SimCardGen::Generate(Content, MissileId, 3, 50, Seed, Legend);
		TestEqual(TEXT("Three lines"), Legend.TierLines.Num(), 3);
		const FString LegendName = Legend.TierLines.Num() > 2 ? Legend.TierLines[2].Modifier : FString();
		LegendNames.Add(LegendName);
		TestEqual(TEXT("Named for its Legendary"), Legend.Name, LegendName);
		FSimCardDef SameRare;
		SimCardGen::Generate(Content, MissileId, 2, 50, Seed, SameRare);
		TestTrue(TEXT("It keeps the Rare it grew from"), Legend.TierLines.Num() > 1 && Legend.TierLines[1].Modifier == SameRare.TierLines[1].Modifier
			&& (SameRare.TierLines[1].Modifier != TEXT("Splitting") || Legend.Effects[0].bSplit));
	}
	TestEqual(TEXT("All three Legendaries turn up"), LegendNames.Num(), 3);
	TestTrue(TEXT("Several Rares turn up"), RareNames.Num() >= 3);

	// A card without its own options still rolls from the shared pools.
	TArray<FString> SharedRares;
	TArray<FString> SharedLegends;
	SimCardGen::AllModifierNames(SharedRares, SharedLegends);
	FSimCardDef Shared;
	if (TestTrue(TEXT("arcane_bolt Rare"), SimCardGen::Generate(Content, FName(TEXT("arcane_bolt")), 2, 50, 3, Shared)) && Shared.TierLines.Num() > 1)
	{
		TestTrue(TEXT("From the shared Rare pool"), SharedRares.Contains(Shared.TierLines[1].Modifier));
	}

	// A patch is checked like a card: a bad one is reported.
	const FString Json = TEXT(R"json({ "cards": [
		{ "id": "patched", "pool": "global", "slot": "Primary", "target": "Enemy", "effects": [ { "type": "Attack" } ],
		  "rares": [ { "name": "Broken", "text": "x", "patch": { "editEffects": [ { "index": 4, "weapon": 2 } ] } } ] }
	] })json");
	FSimContent Bad;
	TArray<FString> Errors;
	FSimContentLoader::LoadFromString(TEXT("cards.json"), Json, Bad, Errors);
	TestTrue(TEXT("Bad editEffects index reported"), Errors.ContainsByPredicate([](const FString& E) { return E.Contains(TEXT("editEffects")); }));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckReworkForetellReachTest, "Adventuring.Sim.DeckRework.ForetellFallbackReach", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckReworkForetellReachTest::RunTest(const FString& Parameters)
{
	// A banked heal from a card with no fixed range (a touch heal) reaches melee reach, 1.5 m, not 1.
	FSimCardDef Touch;
	Touch.Id = FName(TEXT("touch_heal"));
	Touch.Target = ESimCardTarget::AllyOrSelf;
	Touch.RangeKind = ESimCardRange::Melee;
	FSimCardEffect Heal;
	Heal.Type = ESimEffectType::Heal;
	Heal.Value = FSimRange(2.0, 8.0);
	Touch.Effects.Add(Heal);
	const FSimForetoldHeal Banked = SimCombat::MakeForetoldHeal(Touch);
	TestTrue(TEXT("Melee reach"), FMath::IsNearlyEqual(double(Banked.Range), SimGeo::MeleeReach));

	FSimCardDef Ranged = Touch;
	Ranged.RangeKind = ESimCardRange::Fixed;
	Ranged.Range = 9.0;
	TestTrue(TEXT("A fixed range is kept"), FMath::IsNearlyEqual(double(SimCombat::MakeForetoldHeal(Ranged).Range), 9.0));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
