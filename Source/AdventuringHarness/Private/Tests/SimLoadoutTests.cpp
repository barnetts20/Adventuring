// Adventuring - automation tests for the two weapon loadouts (Sam 2026-12-02): attack-type heroes carry a melee
// loadout (main hand and off hand or shield) and a ranged one (a bow, crossbow or thrown weapon) at once. Swings use
// the melee weapon, shots and throws the ranged one, and a card that needs a weapon type can't be played without it.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimCardDefs.h"
#include "SimCards.h"
#include "SimCombat.h"
#include "SimCombatMath.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimDelivery.h"
#include "SimGrid.h"
#include "SimState.h"
#include "SimUnit.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	bool LoadoutLoad(FAutomationTestBase& Test, FSimContent& OutContent)
	{
		TArray<FString> Errors;
		const bool bLoaded = FSimContentLoader::LoadFromDirectory(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")), OutContent, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return bLoaded;
	}

	int32 LoadoutPlace(FAutomationTestBase& Test, const FSimContent& Content, FSimState& State, const TCHAR* TemplateId,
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

	void LoadoutGiveTurn(FSimState& State, int32 UnitId)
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

	/** The weapon named on the attacker's first swing, shot or throw trace in Events (NAME_None if none). */
	FName LoadoutTracedWeapon(const TArray<FSimEvent>& Events, int32 AttackerId, ESimTraceKind& OutKind)
	{
		for (const FSimEvent& Event : Events)
		{
			if (Event.Type == ESimEventType::Traced && Event.SourceId == AttackerId && Event.Trace != ESimTraceKind::Jink)
			{
				OutKind = Event.Trace;
				return Event.Name;
			}
		}
		return NAME_None;
	}

	/** One basic attack from a fresh copy of the fight, so attacks don't spill into each other. */
	FName LoadoutAttackWith(FAutomationTestBase& Test, const FSimContent& Content, const FSimState& Start, int32 AttackerId, int32 TargetId,
		ESimTraceKind& OutKind)
	{
		FSimState State = Start;
		LoadoutGiveTurn(State, AttackerId);
		State.FindUnit(TargetId)->HP = 500;
		TArray<FSimEvent> Events;
		FString Error;
		if (!SimCombat::ApplyCommand(State, Content, FSimCommand::MakeAttack(AttackerId, TargetId), Events, Error))
		{
			Test.AddError(FString::Printf(TEXT("Attack refused: %s"), *Error));
			return NAME_None;
		}
		return LoadoutTracedWeapon(Events, AttackerId, OutKind);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimLoadoutDefaultsTest, "Adventuring.Sim.Loadout.Defaults", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimLoadoutDefaultsTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!LoadoutLoad(*this, Content)) { return false; }

	struct FExpected { const TCHAR* Unit; const TCHAR* Main; const TCHAR* Off; const TCHAR* Ranged; bool bPrefersRanged; };
	const FExpected Expected[] = {
		{ TEXT("guardian_warrior"),  TEXT("longsword"),  TEXT("shield"), TEXT("javelin"),       false },
		{ TEXT("warlord_warrior"),   TEXT("longsword"),  TEXT("shield"), TEXT("javelin"),       false },
		{ TEXT("berserker_warrior"), TEXT("greataxe"),   nullptr,        TEXT("throwing_axe"),  false },
		{ TEXT("assassin_rogue"),    TEXT("shortsword"), TEXT("dagger"), TEXT("shortbow"),      false },
		{ TEXT("marksman_rogue"),    TEXT("shortsword"), nullptr,        TEXT("longbow"),       true },
		{ TEXT("trickster_rogue"),   TEXT("shortsword"), TEXT("dagger"), TEXT("hand_crossbow"), false },
		{ TEXT("zealot_cleric"),     TEXT("mace"),       TEXT("shield"), TEXT("javelin"),       false },
	};
	for (const FExpected& Want : Expected)
	{
		const FSimUnitTemplate* Template = Content.FindUnit(FName(Want.Unit));
		if (!TestNotNull(Want.Unit, Template)) { continue; }
		TestEqual(*FString::Printf(TEXT("%s main hand"), Want.Unit), Template->MainHand, FName(Want.Main));
		TestEqual(*FString::Printf(TEXT("%s off hand"), Want.Unit), Template->OffHand, Want.Off ? FName(Want.Off) : FName());
		TestEqual(*FString::Printf(TEXT("%s ranged"), Want.Unit), Template->Ranged, FName(Want.Ranged));
		TestEqual(*FString::Printf(TEXT("%s prefers ranged"), Want.Unit), Template->bPreferRanged, Want.bPrefersRanged);
	}
	// The new weapons: javelins and throwing axes are thrown from the ranged slot.
	const FSimWeaponDef* Javelin = Content.FindWeapon(FName(TEXT("javelin")));
	const FSimWeaponDef* Axe = Content.FindWeapon(FName(TEXT("throwing_axe")));
	if (TestNotNull(TEXT("Javelin"), Javelin) && TestNotNull(TEXT("Throwing axe"), Axe))
	{
		TestTrue(TEXT("Javelins are thrown, not a bow"), Javelin->HasTag(ESimWeaponTags::Thrown) && !Javelin->IsRanged());
		TestTrue(TEXT("Javelins fly farther than axes"), Javelin->ThrowRange > Axe->ThrowRange);
	}
	// Casters are unchanged: a focus in the main hand and no ranged slot.
	const FSimUnitTemplate* Evoker = Content.FindUnit(FName(TEXT("evoker_magus")));
	TestTrue(TEXT("The Evoker has no ranged slot"), Evoker && Evoker->Ranged.IsNone() && Evoker->MainHand == FName(TEXT("arcane_focus")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimLoadoutAttacksTest, "Adventuring.Sim.Loadout.Attacks", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimLoadoutAttacksTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!LoadoutLoad(*this, Content)) { return false; }

	// Marksman: the bow is its usual weapon, but a swing at someone next to it uses the shortsword.
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(12), SimGeo::Tiles(3));
		State.SeedRng(5);
		const int32 Marksman = LoadoutPlace(*this, Content, State, TEXT("marksman_rogue"), ESimTeam::Party, FIntPoint(0, 1));
		const int32 Far = LoadoutPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(8, 1));
		if (Marksman == INDEX_NONE || Far == INDEX_NONE) { return false; }
		const FSimUnit& Unit = *State.FindUnit(Marksman);
		TestEqual(TEXT("The Marksman's usual loadout is ranged"), SimCombatMath::PrimaryLoadout(Content, Unit), ESimLoadout::Ranged);
		TestEqual(TEXT("Its ranged weapon is the longbow"), SimCombatMath::GetAttackProfile(Content, Unit).Weapon->Id, FName(TEXT("longbow")));
		TestEqual(TEXT("Its melee weapon is the shortsword"), SimCombatMath::GetAttackProfile(Content, Unit, ESimLoadout::Melee).Weapon->Id, FName(TEXT("shortsword")));

		ESimTraceKind Kind = ESimTraceKind::Swing;
		TestEqual(TEXT("A shot at range uses the longbow"), LoadoutAttackWith(*this, Content, State, Marksman, Far, Kind), FName(TEXT("longbow")));
		TestEqual(TEXT("...as a shot"), Kind, ESimTraceKind::Shot);

		// Asked for the sword at range: refused (it doesn't reach).
		FSimState Refused = State;
		LoadoutGiveTurn(Refused, Marksman);
		TArray<FSimEvent> Events;
		FString Error;
		TestFalse(TEXT("The sword doesn't reach 8 tiles"), SimCombat::ApplyCommand(Refused, Content, FSimCommand::MakeAttack(Marksman, Far, ESimLoadout::Melee), Events, Error));
	}

	// Guardian: sword and shield up close, a javelin at someone out of sword reach.
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(12), SimGeo::Tiles(3));
		State.SeedRng(7);
		const int32 Guardian = LoadoutPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(1, 1));
		const int32 Near = LoadoutPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(2, 1));
		const int32 Far = LoadoutPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(5, 1));
		if (Guardian == INDEX_NONE || Near == INDEX_NONE || Far == INDEX_NONE) { return false; }
		TestEqual(TEXT("The Guardian's usual loadout is melee"), SimCombatMath::PrimaryLoadout(Content, *State.FindUnit(Guardian)), ESimLoadout::Melee);

		ESimTraceKind Kind = ESimTraceKind::Shot;
		TestEqual(TEXT("A swing at the adjacent brute uses the longsword"), LoadoutAttackWith(*this, Content, State, Guardian, Near, Kind), FName(TEXT("longsword")));
		TestEqual(TEXT("...as a swing"), Kind, ESimTraceKind::Swing);

		// Move the near brute away: now only the javelin reaches the far one (4.5 m off, inside its 9 m throw).
		FSimState Clear = State;
		Clear.FindUnit(Near)->HP = 0;
		Kind = ESimTraceKind::Swing;
		TestEqual(TEXT("Out of sword reach: the javelin"), LoadoutAttackWith(*this, Content, Clear, Guardian, Far, Kind), FName(TEXT("javelin")));
		TestEqual(TEXT("...as a throw"), Kind, ESimTraceKind::Throw);
		const FSimAttackProfile Throw = SimCombatMath::GetAttackProfile(Content, *Clear.FindUnit(Guardian), ESimLoadout::Ranged);
		TestTrue(TEXT("The javelin profile is a ranged throw at its throwRange"), Throw.bRanged && Throw.bThrown && FMath::IsNearlyEqual(Throw.Range, 9.0));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimLoadoutCardGearTest, "Adventuring.Sim.Loadout.CardGear", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimLoadoutCardGearTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!LoadoutLoad(*this, Content)) { return false; }
	const FSimCardDef* Sniper = Content.FindCard(FName(TEXT("sniper_shot")));
	if (!TestNotNull(TEXT("Sniper Shot"), Sniper)) { return false; }
	TestTrue(TEXT("Sniper Shot needs a Ranged weapon"), EnumHasAnyFlags(Sniper->RequiresWeapon, ESimWeaponTags::Ranged));

	FSimState State;
	State.Grid.Init(SimGeo::Tiles(12), SimGeo::Tiles(3));
	State.SeedRng(9);
	const int32 Assassin = LoadoutPlace(*this, Content, State, TEXT("assassin_rogue"), ESimTeam::Party, FIntPoint(0, 1));
	const int32 Brute = LoadoutPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(8, 1));
	if (Assassin == INDEX_NONE || Brute == INDEX_NONE) { return false; }
	LoadoutGiveTurn(State, Assassin);
	FSimUnit* Unit = State.FindUnit(Assassin);
	Unit->Hand = { Sniper->Id };
	Unit->ResourceCurrent = Unit->ResourceMax;

	// An Assassin with the shortbow in its ranged slot can play it, and it shoots with the bow.
	FString Error;
	TestTrue(TEXT("Playable with a bow in the ranged slot"), SimCards::CanPlayNow(State, Content, *Unit, *Sniper, Error));
	TestEqual(TEXT("Sniper Shot uses the ranged loadout"), SimCards::CardLoadout(Content, *Unit, *Sniper), ESimLoadout::Ranged);
	{
		FSimState Shooting = State;
		Shooting.FindUnit(Brute)->HP = 500;
		TArray<FSimEvent> Events;
		FString PlayError;
		TestTrue(*FString::Printf(TEXT("Sniper Shot plays (%s)"), *PlayError), SimCombat::ApplyCommand(Shooting, Content,
			FSimCommand::MakePlayCard(Assassin, Sniper->Id, Brute), Events, PlayError));
		const FSimAttackProfile Bow = SimCombatMath::GetAttackProfile(Content, *State.FindUnit(Assassin), SimCards::CardLoadout(Content, *State.FindUnit(Assassin), *Sniper));
		TestTrue(TEXT("...its [W] is the shortbow's"), Bow.Weapon && Bow.Weapon->Id == FName(TEXT("shortbow")));
	}

	// With daggers only (nothing in the ranged slot): refused, and the reason says to equip one.
	Unit->Ranged = NAME_None;
	Error.Reset();
	TestFalse(TEXT("Not playable without a bow"), SimCards::CanPlayNow(State, Content, *Unit, *Sniper, Error));
	TestTrue(TEXT("The reason names the weapon"), Error.Contains(TEXT("Ranged weapon equipped")));

	// A swing card still uses the melee loadout while a bow is carried.
	for (const TPair<FName, FSimCardDef>& Pair : Content.Cards)
	{
		if (Pair.Value.Delivery.Kind == ESimDeliveryKind::Swing && !Pair.Value.Tags.Contains(FName(TEXT("Spell"))))
		{
			Unit->Ranged = FName(TEXT("shortbow"));
			TestEqual(*FString::Printf(TEXT("%s swings the melee weapon"), *Pair.Key.ToString()), SimCards::CardLoadout(Content, *Unit, Pair.Value), ESimLoadout::Melee);
			break;
		}
	}
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
