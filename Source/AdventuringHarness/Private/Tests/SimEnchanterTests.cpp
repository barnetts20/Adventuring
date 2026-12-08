// Adventuring - automation tests for the Enchanter cards (design doc, Enchanter table, Sam 2026-12-02): Displacement's
// swap, Mind Shield's reflect, Thought Ward, Mental Atrophy's spreading rot and Brain Rot, Mind Shatter, and that every
// Enchanter card carries its hand-written Rares and Legendary.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimCardDefs.h"
#include "SimCardGen.h"
#include "SimCards.h"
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
	bool EnchanterLoad(FAutomationTestBase& Test, FSimContent& OutContent)
	{
		TArray<FString> Errors;
		const bool bLoaded = FSimContentLoader::LoadFromDirectory(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")), OutContent, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return bLoaded;
	}

	int32 EnchanterPlace(FAutomationTestBase& Test, const FSimContent& Content, FSimState& State, const TCHAR* TemplateId,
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

	void EnchanterGiveTurn(FSimState& State, int32 UnitId)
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

	FSimStatusInstance& EnchanterAddStatus(FSimState& State, int32 UnitId, ESimStatus Status, int32 Duration, int32 SourceId, int32 Magnitude = 0)
	{
		FSimStatusInstance Instance;
		Instance.Status = Status;
		Instance.Duration = Duration;
		Instance.SourceId = SourceId;
		Instance.Magnitude = Magnitude;
		TArray<FSimStatusInstance>& Statuses = State.FindUnit(UnitId)->Statuses;
		return Statuses[Statuses.Add(Instance)];
	}

	/** HP a unit lost in Events. */
	int32 EnchanterHPLost(const TArray<FSimEvent>& Events, int32 UnitId)
	{
		int32 Total = 0;
		for (const FSimEvent& Event : Events)
		{
			Total += Event.Type == ESimEventType::Damaged && Event.TargetId == UnitId ? Event.Value : 0;
		}
		return Total;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimEnchanterCardsTest, "Adventuring.Sim.Enchanter.Cards", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimEnchanterCardsTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!EnchanterLoad(*this, Content)) { return false; }

	// The design doc's eleven, each with its own Rares and Legendary, and none of the old roll-and-save wording.
	const TCHAR* const Ids[] = { TEXT("mind_lash"), TEXT("mental_atrophy"), TEXT("confusion"), TEXT("mud_bomb"), TEXT("slow"), TEXT("sleep"),
		TEXT("charm"), TEXT("paralyze"), TEXT("empower"), TEXT("mind_shield"), TEXT("displacement") };
	for (const TCHAR* Id : Ids)
	{
		const FSimCardDef* Card = Content.FindCard(FName(Id));
		if (!TestNotNull(Id, Card))
		{
			continue;
		}
		TestFalse(FString::Printf(TEXT("%s: no 'Spell attack' wording"), Id), Card->Text.Contains(TEXT("Spell attack")));
		TestFalse(FString::Printf(TEXT("%s: no save wording"), Id), Card->Text.Contains(TEXT("save")));
		TSet<FString> RareNames;
		FString LegendName;
		for (int32 Seed = 1; Seed <= 12; ++Seed)
		{
			FSimCardDef Rare;
			if (TestTrue(FString::Printf(TEXT("%s Rare %d"), Id, Seed), SimCardGen::Generate(Content, FName(Id), 2, 50, Seed, Rare)) && Rare.TierLines.Num() > 1)
			{
				RareNames.Add(Rare.TierLines[1].Modifier);
			}
			FSimCardDef Legend;
			if (TestTrue(FString::Printf(TEXT("%s Legendary %d"), Id, Seed), SimCardGen::Generate(Content, FName(Id), 3, 50, Seed, Legend)) && Legend.TierLines.Num() > 2)
			{
				LegendName = Legend.TierLines[2].Modifier;
			}
		}
		TestTrue(FString::Printf(TEXT("%s: two hand-written Rares come up"), Id), RareNames.Num() >= 2);
		TestFalse(FString::Printf(TEXT("%s: a Legendary"), Id), LegendName.IsEmpty());
	}

	// The Enchanter deals them.
	const FSimUnitTemplate* Enchanter = Content.FindUnit(FName(TEXT("enchanter_magus")));
	if (TestNotNull(TEXT("enchanter_magus"), Enchanter))
	{
		FSimUnit Unit;
		TArray<FString> Errors;
		if (TestTrue(TEXT("Enchanter builds"), FSimUnitFactory::Build(Content, *Enchanter, 0, Unit, Errors)))
		{
			for (const TCHAR* Id : Ids)
			{
				TestTrue(FString::Printf(TEXT("Enchanter deck has %s"), Id), Unit.Deck.Contains(FName(Id)) || Unit.DrawPile.Contains(FName(Id)));
			}
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimEnchanterSwapTest, "Adventuring.Sim.Enchanter.Swap", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimEnchanterSwapTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!EnchanterLoad(*this, Content)) { return false; }
	const FSimCardDef* Swap = Content.FindCard(FName(TEXT("displacement")));
	if (!TestNotNull(TEXT("displacement"), Swap)) { return false; }

	FSimState State;
	State.Grid.Init(SimGeo::Tiles(10), SimGeo::Tiles(3));
	State.SeedRng(1);
	const int32 Me = EnchanterPlace(*this, Content, State, TEXT("enchanter_magus"), ESimTeam::Party, FIntPoint(0, 1));
	const int32 Brute = EnchanterPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(4, 1));
	if (Me == INDEX_NONE || Brute == INDEX_NONE) { return false; }
	EnchanterGiveTurn(State, Me);

	FString Error;
	TestFalse(TEXT("Not with yourself"), SimCards::ValidateTarget(State, Content, *State.FindUnit(Me), *Swap, Me, FSimPos::Unset(), Error));
	TestTrue(TEXT("An enemy in range"), SimCards::ValidateTarget(State, Content, *State.FindUnit(Me), *Swap, Brute, FSimPos::Unset(), Error));

	const FSimPos MineBefore = State.FindUnit(Me)->Position;
	const FSimPos TheirsBefore = State.FindUnit(Brute)->Position;
	TArray<FSimEvent> Events;
	SimCards::Resolve(State, Content, Me, *Swap, Brute, FSimPos::Unset(), Events, false);
	TestTrue(TEXT("The Enchanter stands where the brute stood"), SimGeo::Distance(State.FindUnit(Me)->Position, TheirsBefore) < 0.01);
	TestTrue(TEXT("The brute stands where the Enchanter stood"), SimGeo::Distance(State.FindUnit(Brute)->Position, MineBefore) < 0.01);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimEnchanterMindShieldTest, "Adventuring.Sim.Enchanter.MindShield", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimEnchanterMindShieldTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!EnchanterLoad(*this, Content)) { return false; }
	const FSimCardDef* Darts = Content.FindCard(FName(TEXT("arcane_darts")));
	const FSimCardDef* Rot = Content.FindCard(FName(TEXT("mental_atrophy")));
	if (!TestNotNull(TEXT("arcane_darts"), Darts) || !TestNotNull(TEXT("mental_atrophy"), Rot)) { return false; }

	// Reflect: a blow the shielded ally's Guard soaks lashes 2 Psychic back at the caster; with no Guard it doesn't.
	for (const bool bGuarded : { true, false })
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(10), SimGeo::Tiles(3));
		State.SeedRng(5);
		const int32 Caster = EnchanterPlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Enemy, FIntPoint(0, 1));
		const int32 Ally = EnchanterPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(4, 1));
		if (Caster == INDEX_NONE || Ally == INDEX_NONE) { return false; }
		EnchanterGiveTurn(State, Caster);
		FSimUnit* Shielded = State.FindUnit(Ally);
		Shielded->Guard = Shielded->GuardCap = bGuarded ? 30 : 0;
		EnchanterAddStatus(State, Ally, ESimStatus::Reflecting, 2, Ally, 2);
		const int32 HPBefore = State.FindUnit(Caster)->HP;
		TArray<FSimEvent> Events;
		SimCards::Resolve(State, Content, Caster, *Darts, Ally, FSimPos::Unset(), Events, false);
		const int32 Lost = HPBefore - State.FindUnit(Caster)->HP;
		if (bGuarded)
		{
			TestTrue(TEXT("Guard soaked the darts and the caster took the lash"), Lost >= 1 && Lost <= 3);
		}
		else
		{
			TestEqual(TEXT("No Guard, no lash"), Lost, 0);
		}
	}

	// Thought Ward: the first hindering status an enemy puts on it slides off and spends the ward; the next lands.
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(10), SimGeo::Tiles(3));
		State.SeedRng(2);
		const int32 Caster = EnchanterPlace(*this, Content, State, TEXT("enchanter_magus"), ESimTeam::Enemy, FIntPoint(0, 1));
		const int32 Ally = EnchanterPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(4, 1));
		if (Caster == INDEX_NONE || Ally == INDEX_NONE) { return false; }
		EnchanterGiveTurn(State, Caster);
		EnchanterAddStatus(State, Ally, ESimStatus::Warded, 3, Ally);
		TArray<FSimEvent> Events;
		SimCards::Resolve(State, Content, Caster, *Rot, Ally, FSimPos::Unset(), Events, false);
		TestFalse(TEXT("The rot slid off"), State.FindUnit(Ally)->HasStatus(ESimStatus::Atrophy));
		TestFalse(TEXT("The ward is spent"), State.FindUnit(Ally)->HasStatus(ESimStatus::Warded));
		SimCards::Resolve(State, Content, Caster, *Rot, Ally, FSimPos::Unset(), Events, false);
		TestTrue(TEXT("The second one lands"), State.FindUnit(Ally)->HasStatus(ESimStatus::Atrophy));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimEnchanterAtrophyTest, "Adventuring.Sim.Enchanter.Atrophy", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimEnchanterAtrophyTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!EnchanterLoad(*this, Content)) { return false; }
	const FSimCardDef* Darts = Content.FindCard(FName(TEXT("arcane_darts")));
	if (!TestNotNull(TEXT("arcane_darts"), Darts)) { return false; }

	// Contagious: the host drops and the rot leaps to its nearest friend within 3 m, not to the far one.
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(12), SimGeo::Tiles(3));
		State.SeedRng(4);
		const int32 Me = EnchanterPlace(*this, Content, State, TEXT("enchanter_magus"), ESimTeam::Party, FIntPoint(0, 1));
		const int32 Host = EnchanterPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(4, 1));
		const int32 Near = EnchanterPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(5, 1));
		const int32 Far = EnchanterPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(11, 1));
		if (Me == INDEX_NONE || Host == INDEX_NONE || Near == INDEX_NONE || Far == INDEX_NONE) { return false; }
		EnchanterGiveTurn(State, Me);
		State.FindUnit(Host)->HP = 1;
		EnchanterAddStatus(State, Host, ESimStatus::Atrophy, 2, Me, 4).bSpreads = true;
		TArray<FSimEvent> Events;
		SimCards::Resolve(State, Content, Me, *Darts, Host, FSimPos::Unset(), Events, false);
		TestFalse(TEXT("The host dropped"), State.FindUnit(Host)->IsAlive());
		const FSimStatusInstance* Caught = State.FindUnit(Near)->FindStatus(ESimStatus::Atrophy);
		if (TestNotNull(TEXT("The neighbour caught the rot"), Caught))
		{
			TestEqual(TEXT("Same strength"), Caught->Magnitude, 4);
			TestTrue(TEXT("It keeps spreading"), Caught->bSpreads);
		}
		TestFalse(TEXT("The far one is clear"), State.FindUnit(Far)->HasStatus(ESimStatus::Atrophy));
	}

	// Brain Rot: the same darts from a rotting caster land for less.
	int32 Plain = 0;
	int32 Rotten = 0;
	for (const bool bRot : { false, true })
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(10), SimGeo::Tiles(3));
		State.SeedRng(9);
		const int32 Caster = EnchanterPlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Enemy, FIntPoint(0, 1));
		const int32 Victim = EnchanterPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(4, 1));
		if (Caster == INDEX_NONE || Victim == INDEX_NONE) { return false; }
		EnchanterGiveTurn(State, Caster);
		State.FindUnit(Victim)->Stats.MaxHP = State.FindUnit(Victim)->HP = 200;
		EnchanterAddStatus(State, Victim, ESimStatus::Sundered, 5, Caster, 30); // no Armor: the whole blow shows
		if (bRot)
		{
			EnchanterAddStatus(State, Caster, ESimStatus::Atrophy, 3, Victim, 1).bWeakens = true;
		}
		TArray<FSimEvent> Events;
		SimCards::Resolve(State, Content, Caster, *Darts, Victim, FSimPos::Unset(), Events, false);
		(bRot ? Rotten : Plain) = EnchanterHPLost(Events, Victim);
	}
	TestTrue(TEXT("The darts landed"), Plain > 0);
	TestTrue(FString::Printf(TEXT("Brain Rot takes some off (%d vs %d)"), Rotten, Plain), Rotten < Plain);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimEnchanterMindShatterTest, "Adventuring.Sim.Enchanter.MindShatter", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimEnchanterMindShatterTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!EnchanterLoad(*this, Content)) { return false; }
	FSimCardDef Shatter;
	// (Mind Lash's old Shatter Legendary scaled by status; Phase C rewrote it, so the mechanic is tested on a copy.)
	const FSimCardDef* Lash = Content.FindCard(FName(TEXT("mind_lash")));
	if (!TestNotNull(TEXT("Mind Lash"), Lash) || Lash->Effects.Num() == 0) { return false; }
	Shatter = *Lash;
	Shatter.Effects[0].ValuePerStatus = 1;
	TestEqual(TEXT("It scales by status"), Shatter.Effects.Num() > 0 ? Shatter.Effects[0].ValuePerStatus : 0, 1);

	// Worth more against a target already carrying hindering statuses (capped at 3).
	FSimState State;
	State.Grid.Init(SimGeo::Tiles(10), SimGeo::Tiles(3));
	State.SeedRng(1);
	const int32 Me = EnchanterPlace(*this, Content, State, TEXT("enchanter_magus"), ESimTeam::Party, FIntPoint(0, 1));
	const int32 Brute = EnchanterPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(4, 1));
	if (Me == INDEX_NONE || Brute == INDEX_NONE) { return false; }
	EnchanterGiveTurn(State, Me);
	State.FindUnit(Brute)->Stats.MaxHP = State.FindUnit(Brute)->HP = 200;
	FSimCardTargetOption Option;
	Option.TargetId = Brute;
	const double Bare = SimCards::EstimateValue(State, Content, *State.FindUnit(Me), Shatter, Option);
	EnchanterAddStatus(State, Brute, ESimStatus::Rooted, 2, Me);
	EnchanterAddStatus(State, Brute, ESimStatus::Dazzled, 2, Me);
	EnchanterAddStatus(State, Brute, ESimStatus::Burning, 2, Me, 2);
	const double Loaded = SimCards::EstimateValue(State, Content, *State.FindUnit(Me), Shatter, Option);
	TestTrue(FString::Printf(TEXT("Three statuses add damage (%.2f vs %.2f)"), Loaded, Bare), Loaded > Bare + 1.0);
	return true;
}

#endif
