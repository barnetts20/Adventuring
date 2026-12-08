// Adventuring - automation tests for the full deck pass (design doc "Deck rework" drafts, Sam 2026-12-02): every card
// carries its hand-written Rares and Legendary with no stale roll/save wording, and the engine pieces the pass added:
// the Cleric's Mending, Sheltered, Seared, Aegis, Destined and Doomed.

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
#include "SimGeo.h"
#include "SimGrid.h"
#include "SimState.h"
#include "SimUnit.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	bool PassLoad(FAutomationTestBase& Test, FSimContent& OutContent)
	{
		TArray<FString> Errors;
		const bool bLoaded = FSimContentLoader::LoadFromDirectory(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")), OutContent, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return bLoaded;
	}

	int32 PassPlace(FAutomationTestBase& Test, const FSimContent& Content, FSimState& State, const TCHAR* TemplateId,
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

	void PassGiveTurn(FSimState& State, int32 UnitId)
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

	void PassAddStatus(FSimState& State, int32 UnitId, ESimStatus Status, int32 Duration, int32 SourceId, int32 Magnitude = 0)
	{
		FSimStatusInstance Instance;
		Instance.Status = Status;
		Instance.Duration = Duration;
		Instance.SourceId = SourceId;
		Instance.Magnitude = Magnitude;
		State.FindUnit(UnitId)->Statuses.Add(Instance);
	}

	int32 PassHPLost(const TArray<FSimEvent>& Events, int32 UnitId)
	{
		int32 Total = 0;
		for (const FSimEvent& Event : Events)
		{
			Total += Event.Type == ESimEventType::Damaged && Event.TargetId == UnitId ? Event.Value : 0;
		}
		return Total;
	}

	bool PassTriggered(const TArray<FSimEvent>& Events, const TCHAR* Name)
	{
		return Events.ContainsByPredicate([Name](const FSimEvent& Event) { return Event.Type == ESimEventType::PathTriggered && Event.Name == FName(Name); });
	}

	/** Every id: two hand-written Rares and each of its Legendaries come up, and the text has none of the old roll/save wording. */
	void PassCheckCards(FAutomationTestBase& Test, const FSimContent& Content, const TArray<FString>& Ids)
	{
		const TCHAR* const Stale[] = { TEXT("Spell attack"), TEXT("spell attack"), TEXT("attack roll"), TEXT(" save"), TEXT("high roll"), TEXT("accuracy roll") };
		for (const FString& IdText : Ids)
		{
			const TCHAR* Id = *IdText;
			const FSimCardDef* Card = Content.FindCard(FName(Id));
			if (!Test.TestNotNull(Id, Card))
			{
				continue;
			}
			for (const TCHAR* Word : Stale)
			{
				Test.TestFalse(FString::Printf(TEXT("%s: no '%s' wording"), Id, Word), Card->Text.Contains(Word, ESearchCase::CaseSensitive));
			}
			TSet<FString> RareNames;
			TSet<FString> LegendNames;
			for (int32 Seed = 1; Seed <= 48; ++Seed)
			{
				FSimCardDef Rare;
				if (Test.TestTrue(FString::Printf(TEXT("%s Rare %d"), Id, Seed), SimCardGen::Generate(Content, FName(Id), 2, 50, Seed, Rare)) && Rare.TierLines.Num() > 1)
				{
					RareNames.Add(Rare.TierLines[1].Modifier);
				}
				FSimCardDef Legend;
				if (Test.TestTrue(FString::Printf(TEXT("%s Legendary %d"), Id, Seed), SimCardGen::Generate(Content, FName(Id), 3, 50, Seed, Legend)) && Legend.TierLines.Num() > 2)
				{
					LegendNames.Add(Legend.TierLines[2].Modifier);
				}
			}
			Test.TestTrue(FString::Printf(TEXT("%s: two hand-written Rares come up"), Id), RareNames.Num() >= 2);
			const FSimAuthoredRarity* Authored = Content.AuthoredRarity.Find(FName(Id));
			const int32 Kinds = Authored && Authored->LegendaryKinds > 0 ? Authored->LegendaryKinds : 1;
			Test.TestEqual(FString::Printf(TEXT("%s: each of its Legendaries comes up"), Id), LegendNames.Num(), Kinds);
		}
	}

	/** Every card in each template's built deck passes PassCheckCards. */
	void PassCheckDecks(FAutomationTestBase& Test, const FSimContent& Content, const TArray<FString>& Templates)
	{
		TArray<FString> Ids;
		for (const FString& TemplateId : Templates)
		{
			const FSimUnitTemplate* Template = Content.FindUnit(FName(*TemplateId));
			if (!Test.TestNotNull(*TemplateId, Template))
			{
				continue;
			}
			FSimUnit Unit;
			TArray<FString> Errors;
			if (!Test.TestTrue(FString::Printf(TEXT("%s builds"), *TemplateId), FSimUnitFactory::Build(Content, *Template, 0, Unit, Errors)))
			{
				continue;
			}
			for (const FName& Card : Unit.Deck)
			{
				Ids.AddUnique(Card.ToString());
			}
			for (const FName& Card : Unit.DrawPile)
			{
				Ids.AddUnique(Card.ToString());
			}
		}
		Test.TestTrue(TEXT("Some cards"), Ids.Num() > 0);
		PassCheckCards(Test, Content, Ids);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckPassClericCardsTest, "Adventuring.Sim.DeckPass.ClericCards", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckPassClericCardsTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PassLoad(*this, Content)) { return false; }
	PassCheckDecks(*this, Content, { TEXT("mender_cleric"), TEXT("zealot_cleric"), TEXT("oracle_cleric") });
	const FSimCardDef* Cleave = Content.FindCard(FName(TEXT("holy_cleave")));
	TestNotNull(TEXT("Holy Cleave exists"), Cleave);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckPassClericStatusesTest, "Adventuring.Sim.DeckPass.ClericStatuses", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckPassClericStatusesTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PassLoad(*this, Content)) { return false; }
	const FSimCardDef* Lance = Content.FindCard(FName(TEXT("spirit_lance")));
	const FSimCardDef* Strike = Content.FindCard(FName(TEXT("holy_strike")));
	if (!TestNotNull(TEXT("spirit_lance"), Lance) || !TestNotNull(TEXT("holy_strike"), Strike)) { return false; }

	// Aegis: the next blow that would hurt it is cancelled outright, and the Aegis is spent.
	{
		bool bCancelled = false;
		for (int32 Seed = 1; Seed <= 12 && !bCancelled; ++Seed)
		{
			FSimState State;
			State.Grid.Init(SimGeo::Tiles(10), SimGeo::Tiles(3));
			State.SeedRng(Seed);
			const int32 Caster = PassPlace(*this, Content, State, TEXT("zealot_cleric"), ESimTeam::Party, FIntPoint(0, 1));
			const int32 Ally = PassPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(3, 1));
			if (Caster == INDEX_NONE || Ally == INDEX_NONE) { return false; }
			PassGiveTurn(State, Caster);
			State.FindUnit(Ally)->Stats.MaxHP = State.FindUnit(Ally)->HP = 300;
			PassAddStatus(State, Ally, ESimStatus::Aegis, 2, Ally);
			TArray<FSimEvent> Events;
			SimCards::Resolve(State, Content, Caster, *Lance, Ally, FSimPos::Unset(), Events, false);
			if (PassTriggered(Events, TEXT("Aegis")))
			{
				bCancelled = true;
				TestEqual(TEXT("Aegis: no HP lost"), PassHPLost(Events, Ally), 0);
				TestFalse(TEXT("Aegis is spent"), State.FindUnit(Ally)->HasStatus(ESimStatus::Aegis));
			}
		}
		TestTrue(TEXT("Aegis cancelled a blow"), bCancelled);
	}

	// Doomed: the attacker's next blow goes astray and the doom is spent.
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(10), SimGeo::Tiles(3));
		State.SeedRng(3);
		const int32 Caster = PassPlace(*this, Content, State, TEXT("zealot_cleric"), ESimTeam::Enemy, FIntPoint(0, 1));
		const int32 Ally = PassPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(4, 1));
		if (Caster == INDEX_NONE || Ally == INDEX_NONE) { return false; }
		PassGiveTurn(State, Caster);
		PassAddStatus(State, Caster, ESimStatus::Doomed, 2, Ally);
		TArray<FSimEvent> Events;
		SimCards::Resolve(State, Content, Caster, *Lance, Ally, FSimPos::Unset(), Events, false);
		TestTrue(TEXT("Doomed fired"), PassTriggered(Events, TEXT("Doomed")));
		TestFalse(TEXT("Doomed is spent"), State.FindUnit(Caster)->HasStatus(ESimStatus::Doomed));
	}

	// Destined: the next blow that connects is a critical hit, and the destiny is spent.
	{
		bool bLanded = false;
		for (int32 Seed = 1; Seed <= 12 && !bLanded; ++Seed)
		{
			FSimState State;
			State.Grid.Init(SimGeo::Tiles(10), SimGeo::Tiles(3));
			State.SeedRng(Seed);
			const int32 Me = PassPlace(*this, Content, State, TEXT("zealot_cleric"), ESimTeam::Party, FIntPoint(0, 1));
			const int32 Brute = PassPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(1, 1));
			if (Me == INDEX_NONE || Brute == INDEX_NONE) { return false; }
			PassGiveTurn(State, Me);
			State.FindUnit(Brute)->Stats.MaxHP = State.FindUnit(Brute)->HP = 300;
			PassAddStatus(State, Me, ESimStatus::Destined, 2, Me);
			TArray<FSimEvent> Events;
			SimCards::Resolve(State, Content, Me, *Strike, Brute, FSimPos::Unset(), Events, false);
			if (!State.FindUnit(Me)->HasStatus(ESimStatus::Destined))
			{
				bLanded = true;
				TestTrue(TEXT("Destined: the blow was a critical hit"), Events.ContainsByPredicate([Brute](const FSimEvent& Event) { return Event.TargetId == Brute && Event.bCrit; }));
			}
		}
		TestTrue(TEXT("Destined was spent on a hit"), bLanded);
	}

	// Mending heals, Sheltered gives Guard and Seared burns at the start of the unit's turn.
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(10), SimGeo::Tiles(3));
		State.SeedRng(1);
		const int32 Cleric = PassPlace(*this, Content, State, TEXT("mender_cleric"), ESimTeam::Party, FIntPoint(0, 1));
		const int32 Brute = PassPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(8, 1));
		if (Cleric == INDEX_NONE || Brute == INDEX_NONE) { return false; }
		TArray<FSimEvent> Events;
		SimCombat::StartCombat(State, Content, Events);
		State.FindUnit(Cleric)->HP = State.FindUnit(Cleric)->Stats.MaxHP / 2;
		PassAddStatus(State, Cleric, ESimStatus::Mending, 3, Cleric, 3);
		PassAddStatus(State, Cleric, ESimStatus::Sheltered, 3, Cleric, 2);
		PassAddStatus(State, Brute, ESimStatus::Seared, 3, Cleric, 2);
		Events.Reset();
		FString Error;
		bool bHealed = false, bSheltered = false, bSeared = false;
		for (int32 Step = 0; Step < 12 && !(bHealed && bSheltered && bSeared); ++Step)
		{
			TArray<int32> Active;
			SimCombat::GetActiveUnits(State, Active);
			if (Active.Num() == 0) { break; }
			SimCombat::ApplyCommand(State, Content, FSimCommand::MakeEndTurn(Active[0]), Events, Error);
			for (const FSimEvent& Event : Events)
			{
				bHealed |= Event.Type == ESimEventType::Healed && Event.TargetId == Cleric && Event.Value > 0;
				bSheltered |= Event.Type == ESimEventType::GuardGained && Event.TargetId == Cleric && Event.Value > 0;
				bSeared |= Event.Type == ESimEventType::Damaged && Event.TargetId == Brute && Event.SourceId == Cleric;
			}
		}
		TestTrue(TEXT("Mending healed"), bHealed);
		TestTrue(TEXT("Sheltered gave Guard"), bSheltered);
		TestTrue(TEXT("Seared burned"), bSeared);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckPassMagusCardsTest, "Adventuring.Sim.DeckPass.MagusCards", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckPassMagusCardsTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PassLoad(*this, Content)) { return false; }
	PassCheckDecks(*this, Content, { TEXT("evoker_magus"), TEXT("enchanter_magus"), TEXT("esper_magus") });
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckPassDeflectingTest, "Adventuring.Sim.DeckPass.Deflecting", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckPassDeflectingTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PassLoad(*this, Content)) { return false; }
	const FSimCardDef* Lance = Content.FindCard(FName(TEXT("spirit_lance")));
	const FSimCardDef* Strike = Content.FindCard(FName(TEXT("holy_strike")));
	if (!TestNotNull(TEXT("spirit_lance"), Lance) || !TestNotNull(TEXT("holy_strike"), Strike)) { return false; }

	// Deflection Field: a ranged blow at a deflecting unit veers (and the field stays up); a swing doesn't.
	FSimState State;
	State.Grid.Init(SimGeo::Tiles(10), SimGeo::Tiles(3));
	State.SeedRng(2);
	const int32 Caster = PassPlace(*this, Content, State, TEXT("zealot_cleric"), ESimTeam::Party, FIntPoint(0, 1));
	const int32 Brute = PassPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(4, 1));
	if (Caster == INDEX_NONE || Brute == INDEX_NONE) { return false; }
	PassGiveTurn(State, Caster);
	PassAddStatus(State, Brute, ESimStatus::Deflecting, 2, Brute);
	TArray<FSimEvent> Events;
	SimCards::Resolve(State, Content, Caster, *Lance, Brute, FSimPos::Unset(), Events, false);
	TestTrue(TEXT("The bolt veered"), PassTriggered(Events, TEXT("Deflecting")));
	TestTrue(TEXT("The field stays up"), State.FindUnit(Brute)->HasStatus(ESimStatus::Deflecting));

	State.FindUnit(Caster)->Position = State.FindUnit(Brute)->Position;
	State.FindUnit(Caster)->Position.X -= SimGeo::Tiles(1);
	PassGiveTurn(State, Caster);
	Events.Reset();
	SimCards::Resolve(State, Content, Caster, *Strike, Brute, FSimPos::Unset(), Events, false);
	TestFalse(TEXT("A swing is not deflected"), PassTriggered(Events, TEXT("Deflecting")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckPassWarriorCardsTest, "Adventuring.Sim.DeckPass.WarriorCards", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckPassWarriorCardsTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PassLoad(*this, Content)) { return false; }
	PassCheckDecks(*this, Content, { TEXT("guardian_warrior"), TEXT("warlord_warrior"), TEXT("berserker_warrior") });
	return true;
}

namespace
{
	/** Applies a command, answering each reaction prompt with Pick (or declining), the way the reaction tests do. */
	void PassApply(FSimState& State, const FSimContent& Content, FSimCommand Command, ESimReaction Pick, TArray<FSimEvent>& Events)
	{
		FString Error;
		for (int32 Guard = 0; Guard < 32; ++Guard)
		{
			FSimDecision Decision;
			if (SimCombat::ApplyCommandEx(State, Content, Command, Events, Error, Decision) != ESimApplyResult::NeedsDecision)
			{
				return;
			}
			int32 Answer = INDEX_NONE;
			for (int32 Index = 0; Index < Decision.Options.Num(); ++Index)
			{
				Answer = Decision.Options[Index].Reaction == Pick ? Index : Answer;
			}
			Command.ReactionAnswers.Add(Answer);
		}
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckPassBodyBlockTest, "Adventuring.Sim.DeckPass.BodyBlock", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckPassBodyBlockTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PassLoad(*this, Content)) { return false; }

	// Body Block: an archer shoots the Evoker; the Guardian, a step off to the side, steps into the line and takes it.
	bool bBlocked = false;
	for (int32 Seed = 1; Seed <= 16 && !bBlocked; ++Seed)
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(12), SimGeo::Tiles(6));
		State.SeedRng(Seed);
		const int32 Archer = PassPlace(*this, Content, State, TEXT("bandit_archer"), ESimTeam::Enemy, FIntPoint(0, 2));
		const int32 Ally = PassPlace(*this, Content, State, TEXT("evoker_magus"), ESimTeam::Party, FIntPoint(5, 2));
		const int32 Guard = PassPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(4, 3));
		if (Archer == INDEX_NONE || Ally == INDEX_NONE || Guard == INDEX_NONE) { return false; }
		PassGiveTurn(State, Archer);
		FSimUnit* Guardian = State.FindUnit(Guard);
		Guardian->Hand = { FName(TEXT("body_block")) };
		Guardian->Stats.MaxHP = Guardian->HP = 300;
		const FSimPos Before = Guardian->Position;
		const int32 AllyHP = State.FindUnit(Ally)->HP;
		TArray<FSimEvent> Events;
		PassApply(State, Content, FSimCommand::MakeAttack(Archer, Ally), ESimReaction::BodyBlock, Events);
		const bool bUsed = Events.ContainsByPredicate([](const FSimEvent& Event) { return Event.Type == ESimEventType::ReactionUsed && Event.Name == FName(TEXT("BodyBlock")); });
		if (bUsed)
		{
			bBlocked = true;
			TestEqual(TEXT("The ally is untouched"), State.FindUnit(Ally)->HP, AllyHP);
			const double Stepped = SimGeo::Distance(State.FindUnit(Guard)->Position, Before);
			TestTrue(FString::Printf(TEXT("The Guardian stepped in (%.2f m)"), Stepped), Stepped > 0.1 && Stepped <= SimFormulas::BodyBlockStepMetres + 0.01);
			TestFalse(TEXT("The card is spent"), State.FindUnit(Guard)->Hand.Contains(FName(TEXT("body_block"))));
		}
	}
	TestTrue(TEXT("Body Block was used on a hit"), bBlocked);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckPassHoldTheLineTest, "Adventuring.Sim.DeckPass.HoldTheLine", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckPassHoldTheLineTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PassLoad(*this, Content)) { return false; }

	// Hold the Line: an enemy walking past the Guardian stops when it steps into reach, and takes a free swing.
	FSimState State;
	State.Grid.Init(SimGeo::Tiles(12), SimGeo::Tiles(3));
	State.SeedRng(1);
	const int32 Brute = PassPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(0, 0));
	const int32 Guard = PassPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(5, 1));
	if (Brute == INDEX_NONE || Guard == INDEX_NONE) { return false; }
	PassGiveTurn(State, Brute);
	State.FindUnit(Brute)->Budget.MoveLeft = 30.0;
	PassAddStatus(State, Guard, ESimStatus::Holding, 1, Guard, 0);
	TArray<FSimEvent> Events;
	TArray<FSimPos> Path;
	Path.Add(FSimPos(FIntPoint(10, 0)));
	PassApply(State, Content, FSimCommand::MakeMove(Brute, Path), ESimReaction::None, Events);
	TestTrue(TEXT("Held"), PassTriggered(Events, TEXT("HoldTheLine")));
	TestTrue(TEXT("Stopped short"), State.FindUnit(Brute)->Position.X < FSimPos(FIntPoint(8, 0)).X);
	TestTrue(TEXT("A free swing"), Events.ContainsByPredicate([Guard](const FSimEvent& Event) { return Event.Type == ESimEventType::OpportunityAttack && Event.SourceId == Guard; }));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckPassRogueCardsTest, "Adventuring.Sim.DeckPass.RogueCards", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckPassRogueCardsTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PassLoad(*this, Content)) { return false; }
	PassCheckDecks(*this, Content, { TEXT("assassin_rogue"), TEXT("trickster_rogue"), TEXT("marksman_rogue") });
	const FSimCardDef* Feint = Content.FindCard(FName(TEXT("cheap_trick")));
	if (TestNotNull(TEXT("cheap_trick"), Feint))
	{
		TestEqual(TEXT("Cheap Trick is now Feint"), Feint->Name, FString(TEXT("Feint")));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckPassVenomBloomTest, "Adventuring.Sim.DeckPass.VenomBloom", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckPassVenomBloomTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PassLoad(*this, Content)) { return false; }
	const FSimCardDef* Darts = Content.FindCard(FName(TEXT("arcane_darts")));
	if (!TestNotNull(TEXT("arcane_darts"), Darts)) { return false; }

	// Venom Bloom: a spreading poison bursts onto every friend of the host within 3 m when it drops, not the far one.
	FSimState State;
	State.Grid.Init(SimGeo::Tiles(12), SimGeo::Tiles(3));
	State.SeedRng(4);
	const int32 Me = PassPlace(*this, Content, State, TEXT("enchanter_magus"), ESimTeam::Party, FIntPoint(0, 1));
	const int32 Host = PassPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(4, 1));
	const int32 NearA = PassPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(5, 1));
	const int32 NearB = PassPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(4, 2));
	const int32 Far = PassPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(11, 1));
	if (Me == INDEX_NONE || Host == INDEX_NONE || NearA == INDEX_NONE || NearB == INDEX_NONE || Far == INDEX_NONE) { return false; }
	PassGiveTurn(State, Me);
	State.FindUnit(Host)->HP = 1;
	PassAddStatus(State, Host, ESimStatus::Poisoned, 3, Me, 3);
	State.FindUnit(Host)->Statuses.Last().bSpreads = true;
	TArray<FSimEvent> Events;
	SimCards::Resolve(State, Content, Me, *Darts, Host, FSimPos::Unset(), Events, false);
	TestFalse(TEXT("The host dropped"), State.FindUnit(Host)->IsAlive());
	for (const int32 Near : { NearA, NearB })
	{
		const FSimStatusInstance* Caught = State.FindUnit(Near)->FindStatus(ESimStatus::Poisoned);
		if (TestNotNull(TEXT("A neighbour caught the poison"), Caught))
		{
			TestEqual(TEXT("Same strength"), Caught->Magnitude, 3);
		}
	}
	TestFalse(TEXT("The far one is clear"), State.FindUnit(Far)->HasStatus(ESimStatus::Poisoned));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckPassAlwaysCritTest, "Adventuring.Sim.DeckPass.AlwaysCrit", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckPassAlwaysCritTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PassLoad(*this, Content)) { return false; }
	// "alwaysCrit" (the old Coup de Grace; Phase C rewrote it, so the mechanic is tested on a copy of Finish Them):
	// every blow that lands on a bloodied target is a critical one.
	const FSimCardDef* Finish = Content.FindCard(FName(TEXT("finish_them")));
	if (!TestNotNull(TEXT("Finish Them"), Finish) || Finish->Effects.Num() == 0) { return false; }
	FSimCardDef Coup = *Finish;
	Coup.Effects[0].bAlwaysCrit = true;
	int32 Hits = 0;
	for (int32 Seed = 1; Seed <= 12; ++Seed)
	{
		FSimState State;
		State.Grid.Init(SimGeo::Tiles(6), SimGeo::Tiles(3));
		State.SeedRng(Seed);
		const int32 Me = PassPlace(*this, Content, State, TEXT("assassin_rogue"), ESimTeam::Party, FIntPoint(1, 1));
		const int32 Brute = PassPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(2, 1));
		if (Me == INDEX_NONE || Brute == INDEX_NONE) { return false; }
		PassGiveTurn(State, Me);
		FSimUnit* Target = State.FindUnit(Brute);
		Target->HP = Target->Stats.MaxHP / 2;
		TArray<FSimEvent> Events;
		SimCards::Resolve(State, Content, Me, Coup, Brute, FSimPos::Unset(), Events, false);
		for (const FSimEvent& Event : Events)
		{
			if (Event.Type == ESimEventType::AttackRolled && Event.SourceId == Me && Event.bHit)
			{
				++Hits;
				TestTrue(TEXT("Every hit is a crit"), Event.bCrit);
			}
		}
	}
	TestTrue(TEXT("Some blows landed"), Hits > 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckPassCleaveTest, "Adventuring.Sim.DeckPass.Cleave", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckPassCleaveTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PassLoad(*this, Content)) { return false; }
	const FSimCardDef* Cleave = Content.FindCard(FName(TEXT("cleave")));
	if (!TestNotNull(TEXT("cleave"), Cleave)) { return false; }

	// The Guardian's deck has Cleave (slot 3) and Shield Bash (slot 4).
	FSimState State;
	State.Grid.Init(SimGeo::Tiles(8), SimGeo::Tiles(5));
	State.SeedRng(1);
	const int32 Guard = PassPlace(*this, Content, State, TEXT("guardian_warrior"), ESimTeam::Party, FIntPoint(2, 2));
	const int32 Brute = PassPlace(*this, Content, State, TEXT("orc_brute"), ESimTeam::Enemy, FIntPoint(3, 2));
	if (Guard == INDEX_NONE || Brute == INDEX_NONE) { return false; }
	TestTrue(TEXT("Guardian has Cleave"), State.FindUnit(Guard)->Deck.Contains(FName(TEXT("cleave"))));
	TestTrue(TEXT("Guardian has Shield Bash"), State.FindUnit(Guard)->Deck.Contains(FName(TEXT("shield_bash"))));

	// A longsword sweeps half the arc a greataxe does.
	auto ArcOf = [&](FName Weapon)
	{
		State.FindUnit(Guard)->MainHand = Weapon;
		FSimRng Rng(3);
		FSimCastResult Cast;
		SimDelivery::Cast(State, Content, *State.FindUnit(Guard), *Cleave, State.FindUnit(Brute)->Position, Rng, Cast, Brute);
		const FSimTrace* Blade = Cast.Traces.FindByPredicate([](const FSimTrace& T) { return T.Kind == ESimTraceKind::Swing; });
		return Blade ? FMath::Abs(Blade->ArcFrom - Blade->ArcTo) : 0.0;
	};
	const double Light = ArcOf(FName(TEXT("longsword")));
	const double Heavy = ArcOf(FName(TEXT("greataxe")));
	TestTrue(FString::Printf(TEXT("Greataxe sweeps 180 (%.0f)"), Heavy), FMath::IsNearlyEqual(Heavy, 180.0, 1.0));
	TestTrue(FString::Printf(TEXT("Longsword sweeps 90 (%.0f)"), Light), FMath::IsNearlyEqual(Light, 90.0, 1.0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckPassArcaneBirthrightTest, "Adventuring.Sim.DeckPass.ArcaneBirthright", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckPassArcaneBirthrightTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!PassLoad(*this, Content)) { return false; }

	// The Sorcerer's 25-card draft at fixed rarities by level: { level, Uncommon, Rare, Legendary } (the rest Common).
	const int32 Expected[][4] = { { 1, 0, 0, 0 }, { 2, 25, 0, 0 }, { 6, 20, 5, 0 }, { 11, 10, 10, 5 }, { 16, 5, 10, 10 }, { 20, 0, 0, 25 } };
	for (const TCHAR* TemplateId : { TEXT("wild_sorcerer"), TEXT("godtouched_sorcerer") })
	{
		const FSimUnitTemplate* Template = Content.FindUnit(FName(TemplateId));
		if (!TestNotNull(TemplateId, Template)) { return false; }
		for (const auto& Row : Expected)
		{
			FSimUnit Unit;
			TArray<FString> Errors;
			if (!TestTrue(TEXT("Builds"), FSimUnitFactory::Build(Content, *Template, Row[0], Unit, Errors))) { return false; }
			// A draft: the first 25 distinct cards of the pool, back to their Commons.
			TArray<FName> Draft;
			for (const FName Id : Unit.Deck)
			{
				FName Base = Id;
				int32 Tier = 0, Quality = 0, Seed = 0;
				SimCardGen::ParseInstanceId(Id, Base, Tier, Quality, Seed);
				if (Draft.Num() < SimFormulas::ArcaneBirthrightDraft) { Draft.AddUnique(Base); }
			}
			if (!TestEqual(TEXT("A full draft"), Draft.Num(), SimFormulas::ArcaneBirthrightDraft)) { return false; }
			Unit.Deck = Draft;
			FSimUnitFactory::ApplyArcaneBirthright(Unit, 5);
			int32 Counts[4] = { 0, 0, 0, 0 };
			for (const FName Id : Unit.Deck)
			{
				FName Base;
				int32 Tier = 0, Quality = 0, Seed = 0;
				const bool bInstance = SimCardGen::ParseInstanceId(Id, Base, Tier, Quality, Seed);
				++Counts[bInstance ? FMath::Clamp(Tier, 0, 3) : 0];
				if (!Content.FindCard(Id)) { AddError(FString::Printf(TEXT("%s: %s doesn't resolve"), TemplateId, *Id.ToString())); }
				if (!bInstance && Row[1] + Row[2] + Row[3] == SimFormulas::ArcaneBirthrightDraft) { AddInfo(FString::Printf(TEXT("Left Common: %s"), *Id.ToString())); }
			}
			const FString Where = FString::Printf(TEXT("%s L%d"), TemplateId, Row[0]);
			TestEqual(Where + TEXT(" Uncommon"), Counts[1], Row[1]);
			TestEqual(Where + TEXT(" Rare"), Counts[2], Row[2]);
			TestEqual(Where + TEXT(" Legendary"), Counts[3], Row[3]);
			TestEqual(Where + TEXT(" Common"), Counts[0], SimFormulas::ArcaneBirthrightDraft - Row[1] - Row[2] - Row[3]);
		}
	}

	// Outside the campaign (no draft) the open pool gets the same mix in proportion: an L11 Sorcerer holds Legendaries.
	FSimUnit Open;
	TArray<FString> Errors;
	if (TestTrue(TEXT("Builds at 11"), FSimUnitFactory::Build(Content, *Content.FindUnit(FName(TEXT("wild_sorcerer"))), 11, Open, Errors)))
	{
		const bool bLegend = Open.Deck.ContainsByPredicate([](const FName Id)
		{
			FName Base;
			int32 Tier = 0, Quality = 0, Seed = 0;
			return SimCardGen::ParseInstanceId(Id, Base, Tier, Quality, Seed) && Tier == 3;
		});
		TestTrue(TEXT("The open pool has Legendaries at 11"), bLegend);
	}
	return true;
}

#endif
