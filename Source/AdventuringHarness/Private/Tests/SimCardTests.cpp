// Adventuring - automation tests for cards, decks, resources and statuses.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimCardDefs.h"
#include "SimCards.h"
#include "SimCombat.h"
#include "SimCombatMath.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimGrid.h"
#include "SimState.h"
#include "SimUnit.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	bool CardTestLoadContent(FAutomationTestBase& Test, FSimContent& OutContent)
	{
		TArray<FString> Errors;
		const bool bLoaded = FSimContentLoader::LoadFromDirectory(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")), OutContent, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return bLoaded;
	}

	bool CardTestMakeState(FAutomationTestBase& Test, const TArray<FString>& Rows, uint64 Seed, FSimState& OutState)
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

	int32 CardTestPlace(FAutomationTestBase& Test, const FSimContent& Content, FSimState& State, const TCHAR* TemplateId,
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

	/** Mid-combat state with exactly one unit's turn open and a fresh budget for everyone. */
	void CardTestGiveTurn(FSimState& State, int32 UnitId)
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

	void CardTestAddStatus(FSimState& State, int32 UnitId, ESimStatus Status, int32 Duration, int32 SourceId, int32 Magnitude = 0)
	{
		FSimStatusInstance Instance;
		Instance.Status = Status;
		Instance.Duration = Duration;
		Instance.SourceId = SourceId;
		Instance.Magnitude = Magnitude;
		State.FindUnit(UnitId)->Statuses.Add(Instance);
	}

	int32 CardTestCount(const TArray<FSimEvent>& Events, ESimEventType Type, int32 SourceId = INDEX_NONE)
	{
		int32 Count = 0;
		for (const FSimEvent& Event : Events)
		{
			Count += (Event.Type == Type && (SourceId == INDEX_NONE || Event.SourceId == SourceId)) ? 1 : 0;
		}
		return Count;
	}

	bool CardTestPlay(FSimState& State, const FSimContent& Content, int32 ActorId, const TCHAR* CardId, int32 TargetId,
		FIntPoint Tile, TArray<FSimEvent>& Events, FString& Error)
	{
		return SimCombat::ApplyCommand(State, Content, FSimCommand::MakePlayCard(ActorId, FName(CardId), TargetId, Tile), Events, Error);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCardContentTest, "Adventuring.Sim.Cards.Content", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCardContentTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!CardTestLoadContent(*this, Content))
	{
		return false;
	}

	TestTrue(TEXT("Has cards"), Content.Cards.Num() >= 20);

	const FSimCardDef* Bash = Content.FindCard(FName(TEXT("shield_bash")));
	if (!TestNotNull(TEXT("shield_bash exists"), Bash))
	{
		return false;
	}
	TestEqual(TEXT("Bash effects"), Bash->Effects.Num(), 4);
	TestTrue(TEXT("Bash needs a shield"), EnumHasAnyFlags(Bash->RequiresWeapon, ESimWeaponTags::Shield));
	TestTrue(TEXT("Bash is melee"), Bash->RangeKind == ESimCardRange::Melee);
	TestTrue(TEXT("Bash stuns on 17+"), Bash->Effects[2].Condition.Type == ESimConditionType::NaturalAtLeast && Bash->Effects[2].Condition.Value == 17);
	TestTrue(TEXT("Bash is an attack"), Bash->IsAttack());

	const FSimCardDef* Provoke = Content.FindCard(FName(TEXT("provoke")));
	if (TestNotNull(TEXT("provoke exists"), Provoke))
	{
		TestTrue(TEXT("Fixed range"), Provoke->RangeKind == ESimCardRange::Fixed && Provoke->Range == 3);
	}

	const FSimCardDef* Volley = Content.FindCard(FName(TEXT("volley")));
	if (TestNotNull(TEXT("volley exists"), Volley))
	{
		TestTrue(TEXT("Volley targets a tile"), Volley->Target == ESimCardTarget::Tile);
		TestTrue(TEXT("Volley hits an area at half damage"),
			Volley->Effects[0].Who == ESimEffectWho::EnemiesNearTarget && Volley->Effects[0].Radius == 2 && Volley->Effects[0].bHalfDamage);
		TestEqual(TEXT("Volley costs 2"), Volley->Cost, 2);
	}

	const FSimCardDef* Rally = Content.FindCard(FName(TEXT("rally")));
	if (TestNotNull(TEXT("rally exists"), Rally))
	{
		TestEqual(TEXT("Flat number dice"), Rally->Effects[0].Dice.Bonus, 3);
		TestEqual(TEXT("No dice"), Rally->Effects[0].Dice.Count, 0);
	}

	// Rogue Energy: 3 + Agility modifier, full at the start; warriors start with 0 Fury.
	FSimState State;
	if (!CardTestMakeState(*this, { TEXT("....") }, 1, State))
	{
		return false;
	}
	const int32 Assassin = CardTestPlace(*this, Content, State, TEXT("assassin_rogue"), ESimTeam::Party, FIntPoint(0, 0));
	const int32 Guardian = CardTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(1, 0));
	if (Assassin == INDEX_NONE || Guardian == INDEX_NONE)
	{
		return false;
	}
	const FSimUnit& Rogue = *State.FindUnit(Assassin);
	TestEqual(TEXT("Energy max"), Rogue.ResourceMax, 3 + Rogue.Attributes.Modifier(ESimAttribute::Agility));
	TestEqual(TEXT("Energy starts full"), Rogue.ResourceCurrent, Rogue.ResourceMax);
	TestEqual(TEXT("Rogue deck"), Rogue.Deck.Num(), 7);
	TestEqual(TEXT("Fury starts at 0"), State.FindUnit(Guardian)->ResourceCurrent, 0);
	TestEqual(TEXT("Fury cap"), State.FindUnit(Guardian)->ResourceMax, 8 + State.FindUnit(Guardian)->Attributes.Modifier(ESimAttribute::Might));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCardBadDataTest, "Adventuring.Sim.Cards.BadDataIsReported", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCardBadDataTest::RunTest(const FString& Parameters)
{
	const FString Json = TEXT(R"json({ "cards": [
		{ "id": "no_effects", "pool": "global", "slot": "Primary", "target": "Enemy" },
		{ "id": "bad_status", "pool": "global", "slot": "Primary", "target": "Enemy", "effects": [ { "type": "ApplyStatus", "status": "Sleepy" } ] },
		{ "id": "cost_no_resource", "pool": "global", "slot": "Primary", "target": "Enemy", "cost": 2, "effects": [ { "type": "Attack" } ] },
		{ "id": "move_no_tile", "pool": "global", "slot": "Quick", "target": "Self", "effects": [ { "type": "Move", "distance": 2 } ] },
		{ "id": "bad_range", "pool": "global", "slot": "Primary", "target": "Enemy", "range": "far", "effects": [ { "type": "Attack" } ] },
		{ "id": "good", "pool": "global", "slot": "Primary", "target": "Enemy", "effects": [ { "type": "Attack" } ] }
	] })json");

	FSimContent Content;
	TArray<FString> Errors;
	FSimContentLoader::LoadFromString(TEXT("cards.json"), Json, Content, Errors);
	FSimContentLoader::Validate(Content, Errors);

	auto Mentions = [&Errors](const TCHAR* Needle)
	{
		return Errors.ContainsByPredicate([Needle](const FString& Error) { return Error.Contains(Needle); });
	};
	TestTrue(TEXT("Missing effects reported"), Mentions(TEXT("no_effects")));
	TestTrue(TEXT("Unknown status reported"), Mentions(TEXT("Sleepy")));
	TestTrue(TEXT("Cost without resource reported"), Mentions(TEXT("cost_no_resource")));
	TestTrue(TEXT("Move without a tile target reported"), Mentions(TEXT("move_no_tile")));
	TestTrue(TEXT("Bad range reported"), Mentions(TEXT("bad_range")));
	TestNotNull(TEXT("Good card still loads"), Content.FindCard(FName(TEXT("good"))));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCardDrawRhythmTest, "Adventuring.Sim.Cards.DrawRhythm", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCardDrawRhythmTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!CardTestLoadContent(*this, Content))
	{
		return false;
	}

	// Far apart so nobody can do anything but end turns.
	FSimState State;
	if (!CardTestMakeState(*this, { TEXT("............") }, 5, State))
	{
		return false;
	}
	const int32 Guardian = CardTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(0, 0));
	const int32 Brute = CardTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(11, 0));
	if (Guardian == INDEX_NONE || Brute == INDEX_NONE)
	{
		return false;
	}

	TArray<FSimEvent> Events;
	SimCombat::StartCombat(State, Content, Events);
	TestEqual(TEXT("Opening hand of 3"), State.FindUnit(Guardian)->Hand.Num(), 3);
	TestEqual(TEXT("Rest in the draw pile"), State.FindUnit(Guardian)->DrawPile.Num(), 5);
	TestEqual(TEXT("Monster deck opening hand of 3"), State.FindUnit(Brute)->Hand.Num(), 3);

	// End turns until round 4 starts: that's the first rhythm draw (every 3 rounds).
	FString Error;
	for (int32 Guard = 0; Guard < 20 && State.Round < 4; ++Guard)
	{
		TArray<int32> Active;
		SimCombat::GetActiveUnits(State, Active);
		if (Active.Num() == 0)
		{
			break;
		}
		SimCombat::ApplyCommand(State, Content, FSimCommand::MakeEndTurn(Active[0]), Events, Error);
	}
	TestEqual(TEXT("Round 4"), State.Round, 4);
	TestEqual(TEXT("Drew 1 at round 4"), State.FindUnit(Guardian)->Hand.Num(), 4);
	TestEqual(TEXT("Monsters draw on the same rhythm"), State.FindUnit(Brute)->Hand.Num(), 4);

	// Same seed, same opening hand.
	FSimState Again;
	CardTestMakeState(*this, { TEXT("............") }, 5, Again);
	CardTestPlace(*this, Content, Again, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(0, 0));
	CardTestPlace(*this, Content, Again, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(11, 0));
	TArray<FSimEvent> AgainEvents;
	SimCombat::StartCombat(Again, Content, AgainEvents);
	FSimState Fresh;
	CardTestMakeState(*this, { TEXT("............") }, 5, Fresh);
	CardTestPlace(*this, Content, Fresh, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(0, 0));
	CardTestPlace(*this, Content, Fresh, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(11, 0));
	TArray<FSimEvent> FreshEvents;
	SimCombat::StartCombat(Fresh, Content, FreshEvents);
	TestTrue(TEXT("Shuffles are seeded"), Again.FindUnit(Guardian)->Hand == Fresh.FindUnit(Guardian)->Hand);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCardPlayTest, "Adventuring.Sim.Cards.Play", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCardPlayTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!CardTestLoadContent(*this, Content))
	{
		return false;
	}

	FSimState State;
	if (!CardTestMakeState(*this, { TEXT("......"), TEXT("......"), TEXT("......") }, 3, State))
	{
		return false;
	}
	const int32 Guardian = CardTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(2, 1));
	const int32 Berserker = CardTestPlace(*this, Content, State, TEXT("berserker_warrior"), ESimTeam::Party, FIntPoint(0, 0));
	const int32 Brute = CardTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(3, 1));
	if (Guardian == INDEX_NONE || Berserker == INDEX_NONE || Brute == INDEX_NONE)
	{
		return false;
	}
	CardTestGiveTurn(State, Guardian);
	State.FindUnit(Guardian)->Hand = { FName(TEXT("shield_bash")), FName(TEXT("provoke")), FName(TEXT("execute")) };

	TArray<FSimEvent> Events;
	FString Error;
	if (!TestTrue(TEXT("Play Shield Bash"), CardTestPlay(State, Content, Guardian, TEXT("shield_bash"), Brute, FIntPoint(-1, -1), Events, Error)))
	{
		AddInfo(Error);
		return false;
	}
	TestEqual(TEXT("CardPlayed event"), CardTestCount(Events, ESimEventType::CardPlayed), 1);
	TestEqual(TEXT("One attack"), CardTestCount(Events, ESimEventType::AttackRolled), 1);
	const FSimUnit& G = *State.FindUnit(Guardian);
	TestTrue(TEXT("Primary used"), G.Budget.bPrimaryUsed);
	TestFalse(TEXT("Left the hand"), G.Hand.Contains(FName(TEXT("shield_bash"))));
	TestTrue(TEXT("In the discard pile"), G.DiscardPile.Contains(FName(TEXT("shield_bash"))));

	const FSimEvent* Attack = Events.FindByPredicate([](const FSimEvent& Event) { return Event.Type == ESimEventType::AttackRolled; });
	const FSimUnit& B = *State.FindUnit(Brute);
	if (Attack && B.IsAlive())
	{
		TestTrue(TEXT("Pushed 1 on a hit, not on a miss"), B.Position == (Attack->bHit ? FIntPoint(4, 1) : FIntPoint(3, 1)));
		// The card's own +1 on a hit, plus the Warrior's 2 for landing melee damage (step 6).
		const FSimEvent* Damage = Events.FindByPredicate([](const FSimEvent& Event) { return Event.Type == ESimEventType::Damaged; });
		const bool bLanded = Damage && (Damage->Value + Damage->Absorbed) > 0;
		TestEqual(TEXT("Fury on a hit"), G.ResourceCurrent, Attack->bHit ? 1 + (bLanded ? 2 : 0) : 0);
	}

	TestFalse(TEXT("Can't play a card twice"), CardTestPlay(State, Content, Guardian, TEXT("shield_bash"), Brute, FIntPoint(-1, -1), Events, Error));
	TestFalse(TEXT("No basic attack after a primary card"),
		SimCombat::ApplyCommand(State, Content, FSimCommand::MakeAttack(Guardian, Brute), Events, Error));

	if (B.IsAlive())
	{
		TestTrue(TEXT("Provoke (bonus, range 3)"), CardTestPlay(State, Content, Guardian, TEXT("provoke"), Brute, FIntPoint(-1, -1), Events, Error));
		const FSimStatusInstance* Taunt = State.FindUnit(Brute)->FindStatus(ESimStatus::Taunted);
		TestTrue(TEXT("Brute is Taunted by the Guardian"), Taunt && Taunt->SourceId == Guardian);
	}

	// Cost: Execute needs 3 Fury.
	FSimUnit& Mutable = *State.FindUnit(Guardian);
	Mutable.Budget.bPrimaryUsed = false;
	Mutable.ResourceCurrent = 2;
	const FSimCardDef& Execute = *Content.FindCard(FName(TEXT("execute")));
	TestFalse(TEXT("Can't afford Execute with 2 Fury"), SimCards::CanPlayNow(State, Content, Mutable, Execute, Error));
	Mutable.ResourceCurrent = 3;
	TestTrue(TEXT("Can afford Execute with 3 Fury"), SimCards::CanPlayNow(State, Content, Mutable, Execute, Error));

	// Gear requirement: no shield, no Shield Bash.
	FSimUnit& Bers = *State.FindUnit(Berserker);
	Bers.Hand = { FName(TEXT("shield_bash")) };
	TestFalse(TEXT("Shield Bash needs a shield"), SimCards::CanPlayNow(State, Content, Bers, *Content.FindCard(FName(TEXT("shield_bash"))), Error));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCardStatusRulesTest, "Adventuring.Sim.Cards.StatusRules", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCardStatusRulesTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!CardTestLoadContent(*this, Content))
	{
		return false;
	}

	FSimState State;
	if (!CardTestMakeState(*this, { TEXT("......."), TEXT("......."), TEXT(".......") }, 9, State))
	{
		return false;
	}
	const int32 Guardian = CardTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(2, 1));
	const int32 Assassin = CardTestPlace(*this, Content, State, TEXT("assassin_rogue"), ESimTeam::Party, FIntPoint(3, 0));
	const int32 Brute = CardTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(3, 1));
	const int32 Archer = CardTestPlace(*this, Content, State, TEXT("bandit_archer"), ESimTeam::Enemy, FIntPoint(6, 2));
	if (Guardian == INDEX_NONE || Assassin == INDEX_NONE || Brute == INDEX_NONE || Archer == INDEX_NONE)
	{
		return false;
	}
	CardTestGiveTurn(State, Brute);

	TArray<FSimEvent> Events;
	FString Error;

	// Taunted: must attack the taunter when it can.
	CardTestAddStatus(State, Brute, ESimStatus::Taunted, 1, Guardian);
	TestFalse(TEXT("Taunted brute can't attack the assassin"),
		SimCombat::ApplyCommand(State, Content, FSimCommand::MakeAttack(Brute, Assassin), Events, Error));
	TestTrue(TEXT("Taunted brute can attack the guardian"),
		SimCombat::ApplyCommand(State, Content, FSimCommand::MakeAttack(Brute, Guardian), Events, Error));

	// Silenced: no cards.
	FSimUnit& B = *State.FindUnit(Brute);
	B.Hand = { FName(TEXT("brutal_swing")) };
	B.Budget.bPrimaryUsed = false;
	CardTestAddStatus(State, Brute, ESimStatus::Silenced, 1, Guardian);
	TestFalse(TEXT("Silenced can't play cards"),
		CardTestPlay(State, Content, Brute, TEXT("brutal_swing"), Guardian, FIntPoint(-1, -1), Events, Error));

	// Rooted: no moving.
	CardTestAddStatus(State, Brute, ESimStatus::Rooted, 1, Guardian);
	TestFalse(TEXT("Rooted can't move"),
		SimCombat::ApplyCommand(State, Content, FSimCommand::MakeMove(Brute, { FIntPoint(4, 1) }), Events, Error));

	// Hidden: only attackable from an adjacent tile.
	const FSimUnit& ArcherUnit = *State.FindUnit(Archer);
	const FSimAttackProfile Bow = SimCombatMath::GetAttackProfile(Content, ArcherUnit);
	TestTrue(TEXT("Archer can shoot the assassin"), SimCombatMath::CanAttackFrom(State, Bow, ArcherUnit, ArcherUnit.Position, *State.FindUnit(Assassin)));
	CardTestAddStatus(State, Assassin, ESimStatus::Hidden, 1, Assassin);
	TestFalse(TEXT("Archer can't shoot a Hidden assassin"), SimCombatMath::CanAttackFrom(State, Bow, ArcherUnit, ArcherUnit.Position, *State.FindUnit(Assassin)));
	const FSimAttackProfile Axe = SimCombatMath::GetAttackProfile(Content, B);
	TestTrue(TEXT("Adjacent brute can still hit a Hidden assassin"), SimCombatMath::CanAttackFrom(State, Axe, B, B.Position, *State.FindUnit(Assassin)));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCardStunPoisonTest, "Adventuring.Sim.Cards.StunAndPoison", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCardStunPoisonTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!CardTestLoadContent(*this, Content))
	{
		return false;
	}

	FSimState State;
	if (!CardTestMakeState(*this, { TEXT("............") }, 21, State))
	{
		return false;
	}
	const int32 Guardian = CardTestPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(0, 0));
	const int32 Brute = CardTestPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(11, 0));
	if (Guardian == INDEX_NONE || Brute == INDEX_NONE)
	{
		return false;
	}

	TArray<FSimEvent> Events;
	SimCombat::StartCombat(State, Content, Events);
	TArray<int32> Active;
	SimCombat::GetActiveUnits(State, Active);
	if (!TestEqual(TEXT("One unit acts first"), Active.Num(), 1))
	{
		return false;
	}
	const int32 First = Active[0];
	const int32 Second = First == Guardian ? Brute : Guardian;

	CardTestAddStatus(State, Second, ESimStatus::Stunned, 1, First);
	CardTestAddStatus(State, Second, ESimStatus::Poisoned, 2, First, 2);
	const int32 HPBefore = State.FindUnit(Second)->HP;

	Events.Reset();
	FString Error;
	TestTrue(TEXT("First ends turn"), SimCombat::ApplyCommand(State, Content, FSimCommand::MakeEndTurn(First), Events, Error));

	TestEqual(TEXT("Stunned unit loses its turn"), CardTestCount(Events, ESimEventType::TurnSkipped, Second), 1);
	TestEqual(TEXT("Poison ticks for 2"), State.FindUnit(Second)->HP, HPBefore - 2);
	TestEqual(TEXT("Back to round 2"), State.Round, 2);
	SimCombat::GetActiveUnits(State, Active);
	TestTrue(TEXT("First acts again"), Active.Num() == 1 && Active[0] == First);
	TestFalse(TEXT("Stun wore off"), State.FindUnit(Second)->HasStatus(ESimStatus::Stunned));
	const FSimStatusInstance* Poison = State.FindUnit(Second)->FindStatus(ESimStatus::Poisoned);
	TestTrue(TEXT("Poison has a turn left"), Poison && Poison->Duration == 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCardAreaAndMovementTest, "Adventuring.Sim.Cards.AreaAndMovement", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCardAreaAndMovementTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!CardTestLoadContent(*this, Content))
	{
		return false;
	}

	FSimState State;
	if (!CardTestMakeState(*this, { TEXT("............"), TEXT("............"), TEXT("............"), TEXT("............"), TEXT("............") }, 4, State))
	{
		return false;
	}
	const int32 Marksman = CardTestPlace(*this, Content, State, TEXT("marksman_rogue"), ESimTeam::Party, FIntPoint(0, 2));
	const int32 Berserker = CardTestPlace(*this, Content, State, TEXT("berserker_warrior"), ESimTeam::Party, FIntPoint(1, 4));
	const int32 G1 = CardTestPlace(*this, Content, State, TEXT("goblin_skirmisher"), ESimTeam::Enemy, FIntPoint(6, 1));
	const int32 G2 = CardTestPlace(*this, Content, State, TEXT("goblin_skirmisher"), ESimTeam::Enemy, FIntPoint(7, 2));
	const int32 G3 = CardTestPlace(*this, Content, State, TEXT("goblin_skirmisher"), ESimTeam::Enemy, FIntPoint(6, 3));
	const int32 G4 = CardTestPlace(*this, Content, State, TEXT("goblin_skirmisher"), ESimTeam::Enemy, FIntPoint(10, 2));
	const int32 G5 = CardTestPlace(*this, Content, State, TEXT("goblin_skirmisher"), ESimTeam::Enemy, FIntPoint(2, 4));
	if (Marksman == INDEX_NONE || Berserker == INDEX_NONE || G1 == INDEX_NONE || G2 == INDEX_NONE || G3 == INDEX_NONE
		|| G4 == INDEX_NONE || G5 == INDEX_NONE)
	{
		return false;
	}

	// Volley: every enemy within 2 of the point.
	CardTestGiveTurn(State, Marksman);
	FSimUnit& M = *State.FindUnit(Marksman);
	M.Hand = { FName(TEXT("volley")) };
	const FSimCardDef& Volley = *Content.FindCard(FName(TEXT("volley")));
	TArray<int32> Affected;
	SimCards::CollectAffected(State, M, Volley, Volley.Effects[0], INDEX_NONE, FIntPoint(7, 2), Affected);
	const TArray<int32> Expected = { G1, G2, G3 };
	TestTrue(TEXT("Volley area: three goblins, not the far one"), Affected == Expected);

	TArray<FSimEvent> Events;
	FString Error;
	const int32 EnergyBefore = M.ResourceCurrent;
	TestTrue(TEXT("Play Volley"), CardTestPlay(State, Content, Marksman, TEXT("volley"), INDEX_NONE, FIntPoint(7, 2), Events, Error));
	TestEqual(TEXT("Three attacks"), CardTestCount(Events, ESimEventType::AttackRolled), 3);
	TestEqual(TEXT("Paid 2 Energy"), State.FindUnit(Marksman)->ResourceCurrent, EnergyBefore - 2);

	// Leap: jump over an enemy, no opportunity attack.
	CardTestGiveTurn(State, Berserker);
	FSimUnit& Bers = *State.FindUnit(Berserker);
	Bers.Hand = { FName(TEXT("leap")) };
	Events.Reset();
	TestFalse(TEXT("Leap is limited to 3"), CardTestPlay(State, Content, Berserker, TEXT("leap"), INDEX_NONE, FIntPoint(5, 4), Events, Error));
	TestFalse(TEXT("Can't land on a unit"), CardTestPlay(State, Content, Berserker, TEXT("leap"), INDEX_NONE, FIntPoint(2, 4), Events, Error));
	TestTrue(TEXT("Leap over the goblin"), CardTestPlay(State, Content, Berserker, TEXT("leap"), INDEX_NONE, FIntPoint(3, 4), Events, Error));
	TestTrue(TEXT("Landed"), State.FindUnit(Berserker)->Position == FIntPoint(3, 4));
	TestEqual(TEXT("Jumping doesn't provoke"), CardTestCount(Events, ESimEventType::OpportunityAttack), 0);
	TestTrue(TEXT("Quick slot used"), State.FindUnit(Berserker)->Budget.bQuickUsed);

	// CreateTerrain, from a card defined in the test.
	const FString Json = TEXT(R"json({ "cards": [ { "id": "test_caltrops", "name": "Caltrops", "pool": "global", "slot": "Bonus",
		"target": "Tile", "range": 3, "effects": [ { "type": "CreateTerrain", "terrain": "Difficult", "radius": 1, "duration": 2 } ] } ] })json");
	TArray<FString> Errors;
	if (!TestTrue(TEXT("Test card loads"), FSimContentLoader::LoadFromString(TEXT("cards.json"), Json, Content, Errors)))
	{
		for (const FString& LoadError : Errors)
		{
			AddError(LoadError);
		}
		return false;
	}
	State.FindUnit(Berserker)->Hand = { FName(TEXT("test_caltrops")) };
	TestTrue(TEXT("Throw caltrops"), CardTestPlay(State, Content, Berserker, TEXT("test_caltrops"), INDEX_NONE, FIntPoint(5, 3), Events, Error));
	TestTrue(TEXT("Center is difficult"), State.Grid.GetTile(FIntPoint(5, 3)).Type == ESimTileType::Difficult);
	TestTrue(TEXT("Edge is difficult"), State.Grid.GetTile(FIntPoint(4, 2)).Type == ESimTileType::Difficult);
	TestTrue(TEXT("Outside is untouched"), State.Grid.GetTile(FIntPoint(3, 3)).Type == ESimTileType::Open);
	TestEqual(TEXT("Nine tiles recorded"), State.TerrainChanges.Num(), 9);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
