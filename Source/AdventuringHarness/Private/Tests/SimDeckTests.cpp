// Adventuring - automation tests for 25-slot decks: base decks, subclass alternates, tiers and the creation roll.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimCardDefs.h"
#include "SimCardGen.h"
#include "SimCombat.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimFormulas.h"
#include "SimGrid.h"
#include "SimRng.h"
#include "SimState.h"
#include "SimUnit.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	bool DeckTestLoadContent(FAutomationTestBase& Test, FSimContent& OutContent)
	{
		TArray<FString> Errors;
		const bool bLoaded = FSimContentLoader::LoadFromDirectory(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")), OutContent, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return bLoaded;
	}

	bool DeckTestBuild(FAutomationTestBase& Test, const FSimContent& Content, const TCHAR* TemplateId, FSimUnit& OutUnit)
	{
		const FSimUnitTemplate* Template = Content.FindUnit(FName(TemplateId));
		if (!Template)
		{
			Test.AddError(FString::Printf(TEXT("Missing unit template '%s'"), TemplateId));
			return false;
		}
		TArray<FString> Errors;
		if (!FSimUnitFactory::Build(Content, *Template, 0, OutUnit, Errors))
		{
			for (const FString& Error : Errors)
			{
				Test.AddError(Error);
			}
			return false;
		}
		return true;
	}

	/** Every deck card sits in its own numbered slot, 1 to 25, once. */
	void DeckTestCheckSlots(FAutomationTestBase& Test, const FSimContent& Content, const FSimUnit& Unit, const TCHAR* What)
	{
		Test.TestEqual(FString::Printf(TEXT("%s: 25 cards"), What), Unit.Deck.Num(), SimFormulas::DeckSlots);
		for (int32 Index = 0; Index < Unit.Deck.Num(); ++Index)
		{
			const FSimCardDef* Card = Content.FindCard(Unit.Deck[Index]);
			if (Test.TestNotNull(FString::Printf(TEXT("%s: card %d exists"), What, Index + 1), Card))
			{
				Test.TestEqual(FString::Printf(TEXT("%s: %s sits in its own slot"), What, *Card->Id.ToString()), Card->Number, Index + 1);
			}
		}
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckBaseDeckTest, "Adventuring.Sim.Deck.BaseDeckAndAlternates", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckBaseDeckTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!DeckTestLoadContent(*this, Content))
	{
		return false;
	}
	const FSimClassDef* Warrior = Content.FindClass(FName(TEXT("warrior")));
	if (!TestNotNull(TEXT("warrior class"), Warrior))
	{
		return false;
	}
	TestEqual(TEXT("Warrior base deck has 25 slots"), Warrior->BaseDeck.Num(), SimFormulas::DeckSlots);

	FSimUnit Guardian;
	FSimUnit Berserker;
	if (!DeckTestBuild(*this, Content, TEXT("guardian_warrior"), Guardian) || !DeckTestBuild(*this, Content, TEXT("berserker_warrior"), Berserker))
	{
		return false;
	}
	DeckTestCheckSlots(*this, Content, Guardian, TEXT("Guardian"));
	DeckTestCheckSlots(*this, Content, Berserker, TEXT("Berserker"));

	TestEqual(TEXT("Guardian: Cleave in slot 3 (any melee weapon, deck pass)"), Guardian.Deck[2], FName(TEXT("cleave")));
	TestEqual(TEXT("Guardian: Shield Bash in slot 4"), Guardian.Deck[3], FName(TEXT("shield_bash")));
	TestEqual(TEXT("Guardian: Shield Wall in slot 19"), Guardian.Deck[18], FName(TEXT("shield_wall")));
	TestEqual(TEXT("Guardian: Taunting Shout in slot 15"), Guardian.Deck[14], FName(TEXT("taunting_shout")));
	TestEqual(TEXT("Guardian: Body Block in slot 22"), Guardian.Deck[21], FName(TEXT("body_block")));
	TestEqual(TEXT("Guardian: Hold the Line in slot 17"), Guardian.Deck[16], FName(TEXT("hold_the_line")));
	TestEqual(TEXT("Guardian: Defiant Stand in slot 18"), Guardian.Deck[17], FName(TEXT("defiant_stand")));

	TestEqual(TEXT("Berserker: War Cry in slot 15"), Berserker.Deck[14], FName(TEXT("war_cry")));
	TestEqual(TEXT("Berserker: Blood Frenzy in slot 16"), Berserker.Deck[15], FName(TEXT("blood_frenzy")));
	TestFalse(TEXT("Berserker: no Provoke"), Berserker.Deck.Contains(FName(TEXT("provoke"))));
	TestTrue(TEXT("Berserker keeps Cleave"), Berserker.Deck.Contains(FName(TEXT("cleave"))));
	TestFalse(TEXT("Commons by default"), Berserker.Deck.ContainsByPredicate([&Content](const FName Id) { return Content.FindCard(Id)->Rarity != FName(TEXT("Common")); }));

	// Slot mutations: "card@N" puts a card into slot N, even a second copy of one already in the deck.
	FSimUnitTemplate Mutated = *Content.FindUnit(FName(TEXT("berserker_warrior")));
	Mutated.DeckSwaps.Add(FName(TEXT("cleave@4")));
	Mutated.DeckSwaps.Add(FName(TEXT("shield_bash@5")));
	FSimUnit Mutant;
	TArray<FString> MutantErrors;
	if (TestTrue(TEXT("Mutated deck builds"), FSimUnitFactory::Build(Content, Mutated, 0, Mutant, MutantErrors)))
	{
		TestEqual(TEXT("Mutation: still 25 cards"), Mutant.Deck.Num(), SimFormulas::DeckSlots);
		TestEqual(TEXT("Mutation: Cleave in slot 3"), Mutant.Deck[2], FName(TEXT("cleave")));
		TestEqual(TEXT("Mutation: a second Cleave in slot 4"), Mutant.Deck[3], FName(TEXT("cleave")));
		TestEqual(TEXT("Mutation: Shield Bash in slot 5"), Mutant.Deck[4], FName(TEXT("shield_bash")));
		TestFalse(TEXT("Mutation: Pommel Strike gave up its slot"), Mutant.Deck.Contains(FName(TEXT("pommel_strike"))));
		TestFalse(TEXT("Mutation: Hamstring Cut gave up its slot"), Mutant.Deck.Contains(FName(TEXT("hamstring_cut"))));
		// Each copy is its own card: one can be Rare while the other is Uncommon.
		Mutant.Level = SimFormulas::RareUnlockLevel;
		FSimUnitFactory::SetSlotTier(Content, Mutant, 3, 2, 12, 40);
		FSimUnitFactory::SetSlotTier(Content, Mutant, 2, 1, 12, 41);
		TestEqual(TEXT("Mutation: slot 4 copy is Rare"), Mutant.CardTier(*Content.FindCard(Mutant.Deck[3])), 2);
		TestEqual(TEXT("Mutation: slot 3 copy is Uncommon"), Mutant.CardTier(*Content.FindCard(Mutant.Deck[2])), 1);
	}
	FName ParsedId;
	int32 ParsedSlot = 0;
	TestFalse(TEXT("card@x doesn't parse"), SimDeck::ParseSwap(FName(TEXT("cleave@x")), ParsedId, ParsedSlot));

	// A mutation stays in its card's role band: offense (Cleave, slot 3) can't take a mobility slot.
	FSimUnitTemplate CrossBand = *Content.FindUnit(FName(TEXT("berserker_warrior")));
	CrossBand.DeckSwaps.Add(FName(TEXT("cleave@13")));
	FSimUnit CrossOut;
	TArray<FString> CrossErrors;
	TestFalse(TEXT("A cross-band mutation is refused"), FSimUnitFactory::Build(Content, CrossBand, 0, CrossOut, CrossErrors));
	TestEqual(TEXT("Bands: 10 offense, 11 mobility, 22 support, 23 utility"),
		FString::Printf(TEXT("%d%d%d%d"), SimFormulas::SlotBand(10), SimFormulas::SlotBand(11), SimFormulas::SlotBand(22), SimFormulas::SlotBand(23)), FString(TEXT("0134")));

	// A swap whose slot doesn't exist fails the build.
	FSimUnitTemplate Bad = *Content.FindUnit(FName(TEXT("berserker_warrior")));
	Bad.DeckSwaps.Add(FName(TEXT("taunting_throw")));
	FSimUnit Out;
	TArray<FString> Errors;
	TestFalse(TEXT("A swap with no slot is refused"), FSimUnitFactory::Build(Content, Bad, 0, Out, Errors));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckTiersTest, "Adventuring.Sim.Deck.Tiers", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckTiersTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!DeckTestLoadContent(*this, Content))
	{
		return false;
	}
	TestEqual(TEXT("Rarity tier: Uncommon"), SimFormulas::RarityTier(FName(TEXT("Uncommon"))), 1);
	TestEqual(TEXT("Rarity tier: Legendary"), SimFormulas::RarityTier(FName(TEXT("Legendary"))), 3);
	TestEqual(TEXT("Epic is gone"), SimFormulas::RarityTier(FName(TEXT("Epic"))), -1);

	// Creation roll brackets on a percentile + 5 a point of Luck: 1-45, 46-85, 86+, Legendary in the top 5% at Luck +2.
	TestEqual(TEXT("45 Common"), SimFormulas::DeckRollTier(45, 0), 0);
	TestEqual(TEXT("46 Uncommon"), SimFormulas::DeckRollTier(46, 0), 1);
	TestEqual(TEXT("85 Uncommon"), SimFormulas::DeckRollTier(85, 0), 1);
	TestEqual(TEXT("86 Rare"), SimFormulas::DeckRollTier(86, 0), 2);
	TestEqual(TEXT("Top roll at Luck +1 is Rare"), SimFormulas::DeckRollTier(100, 1), 2);
	TestEqual(TEXT("Top roll at Luck +2 is Legendary"), SimFormulas::DeckRollTier(96, 2), 3);
	TestEqual(TEXT("95 at Luck +3 is Rare"), SimFormulas::DeckRollTier(95, 3), 2);
	TestEqual(TEXT("Luck -1 drops a 46 to Common"), SimFormulas::DeckRollTier(46, -1), 0);

	FSimUnit Guardian;
	if (!DeckTestBuild(*this, Content, TEXT("guardian_warrior"), Guardian))
	{
		return false;
	}
	Guardian.Level = SimFormulas::LegendaryUnlockLevel; // every tier unlocked for the slot checks below
	// Provoke has its own Rares and Legendary now (deck pass): the old hand-written roars stand aside, and a tier above
	// Common is an instance of Provoke in the same slot.
	{
		FSimUnit Berserker;
		if (DeckTestBuild(*this, Content, TEXT("warlord_warrior"), Berserker))
		{
			Berserker.Level = SimFormulas::LegendaryUnlockLevel;
			const FName Provoke(TEXT("provoke"));
			const int32 Slot = Berserker.Deck.IndexOfByKey(Provoke);
			if (TestTrue(TEXT("Warlord keeps Provoke"), Slot != INDEX_NONE))
			{
				const FName Uncommon = FSimUnitFactory::SetCardTier(Content, Berserker, Provoke, 1);
				TestNotEqual(TEXT("Not Challenging Roar any more"), Uncommon, FName(TEXT("challenging_roar")));
				TestEqual(TEXT("An instance of Provoke"), Content.FindCard(Uncommon) ? Content.FindCard(Uncommon)->VariantOf : NAME_None, Provoke);
				TestEqual(TEXT("Same slot"), Berserker.Deck[Slot], Uncommon);
				TestEqual(TEXT("Still 25 cards"), Berserker.Deck.Num(), SimFormulas::DeckSlots);
			}
		}
	}

	// Generated tiers: no hand-written Sunder, so a tier above Common is an instance with its own values.
	const FName Sunder(TEXT("sunder"));
	const FName UncommonSunder = FSimUnitFactory::SetCardTier(Content, Guardian, Sunder, 1, 12, 5);
	TestEqual(TEXT("Uncommon Sunder is an instance"), UncommonSunder, SimCardGen::InstanceId(Sunder, 1, 12, 5));
	const FSimCardDef* SunderDef = Content.FindCard(UncommonSunder);
	if (!TestNotNull(TEXT("Instance builds"), SunderDef))
	{
		return false;
	}
	TestEqual(TEXT("Instance rarity"), SunderDef->Rarity, FName(TEXT("Uncommon")));
	TestEqual(TEXT("Instance keeps its slot"), SunderDef->Number, Content.FindCard(Sunder)->Number);
	TestEqual(TEXT("Instance names its Common"), SunderDef->VariantOf, Sunder);
	// Quality 12 of 100: 0.84 of a 1-6 step plus 0.17 flat, in tenths.
	const FSimRange ExpectedAdd = (SimCardGen::DefaultStep * SimCardGen::TierStepScale(1, 12) + SimCardGen::TierFlat(1, 12)).Tenths();
	TestTrue(*FString::Printf(TEXT("Uncommon: a weapon-only attack gains %s (got %s)"), *ExpectedAdd.ToString(), *SunderDef->Effects[0].Value.ToString()),
		SunderDef->Effects[0].Value == ExpectedAdd);
	TestTrue(TEXT("Uncommon: a real-numbered range"), SunderDef->Effects[0].Value.Min != FMath::FloorToDouble(SunderDef->Effects[0].Value.Min)
		|| SunderDef->Effects[0].Value.Max != FMath::FloorToDouble(SunderDef->Effects[0].Value.Max));
	TestEqual(TEXT("Uncommon: no riders"), SunderDef->Effects.Num(), Content.FindCard(Sunder)->Effects.Num());
	TestTrue(TEXT("Same id, same card"), Content.FindCard(UncommonSunder) == SunderDef);
	const FName LegendarySunder = FSimUnitFactory::SetCardTier(Content, Guardian, UncommonSunder, 3, 12, 5);
	const FSimCardDef* Legend = Content.FindCard(LegendarySunder);
	if (TestNotNull(TEXT("Legendary instance"), Legend))
	{
		TestEqual(TEXT("Legendary is generated too"), Legend->Rarity, FName(TEXT("Legendary")));
		// Stacked rarity: the Uncommon line's range stays as it was; Rare and Legendary add a line each.
		TestTrue(TEXT("Legendary keeps the Uncommon's range"), Legend->Effects[0].Value == SunderDef->Effects[0].Value);
		TestEqual(TEXT("Legendary: three tier lines over the Common's text"), Legend->TierLines.Num(), 3);
		TestTrue(TEXT("Legendary: lines in tier order"), Legend->TierLines.Num() == 3 && Legend->TierLines[0].Tier == 1
			&& Legend->TierLines[1].Tier == 2 && Legend->TierLines[2].Tier == 3);
		TestTrue(TEXT("Legendary: named"), Legend->Name.Len() > 3);
		TestFalse(TEXT("Legendary: flavor text"), Legend->Flavor.IsEmpty());
	}

	// Level gate: Commons only at 1, Uncommon from 2, Rare from 5, Legendary from 11. A Legendary Provoke grows with the hero.
	TestEqual(TEXT("Max tier at 1"), SimFormulas::MaxCardTier(1), 0);
	TestEqual(TEXT("Max tier at 2"), SimFormulas::MaxCardTier(2), 1);
	TestEqual(TEXT("Max tier at 4"), SimFormulas::MaxCardTier(4), 1);
	TestEqual(TEXT("Max tier at 5"), SimFormulas::MaxCardTier(5), 2);
	TestEqual(TEXT("Max tier at 10"), SimFormulas::MaxCardTier(10), 2);
	TestEqual(TEXT("Max tier at 11"), SimFormulas::MaxCardTier(11), 3);
	TestEqual(TEXT("Rare unlocks at 5"), SimFormulas::TierUnlockLevel(2), 5);
	{
		const FName Provoke(TEXT("provoke"));
		FSimUnitTemplate Owned = *Content.FindUnit(FName(TEXT("warlord_warrior")));
		Owned.DeckTiers.Add(Provoke, 3);
		Owned.DeckTiers.Add(Sunder, 2);
		const int32 Levels[] = { 1, 2, 5, 11 };
		for (int32 Step = 0; Step < 4; ++Step)
		{
			FSimUnit Gated;
			TArray<FString> GateErrors;
			if (TestTrue(TEXT("Gated build"), FSimUnitFactory::Build(Content, Owned, Levels[Step], Gated, GateErrors)))
			{
				const int32 ProvokeSlot = Content.FindCard(Provoke)->Number - 1;
				TestEqual(FString::Printf(TEXT("Legendary Provoke at level %d"), Levels[Step]), Gated.CardTier(*Content.FindCard(Gated.Deck[ProvokeSlot])),
					SimFormulas::MaxCardTier(Levels[Step]));
				TestEqual(FString::Printf(TEXT("Rare Sunder at level %d"), Levels[Step]), Gated.CardTier(*Content.FindCard(Gated.Deck[0])),
					FMath::Min(2, SimFormulas::MaxCardTier(Levels[Step])));
			}
		}
		// An owned Legendary instance listed straight in a deck: at level 5 it is the Rare with the same lines, less the last.
		Owned.DeckTiers.Reset();
		Owned.DeckSwaps.Add(SimCardGen::InstanceId(Sunder, 3, 14, 77));
		FSimUnit AtSix;
		TArray<FString> SixErrors;
		if (TestTrue(TEXT("Instance in a deck builds"), FSimUnitFactory::Build(Content, Owned, SimFormulas::RareUnlockLevel, AtSix, SixErrors)))
		{
			TestEqual(TEXT("Legendary instance gated to Rare"), AtSix.Deck[0], SimCardGen::InstanceId(Sunder, 2, 14, 77));
			const FString RareName = Content.FindCard(AtSix.Deck[0])->Name;
			const FString LegendName = Content.FindCard(SimCardGen::InstanceId(Sunder, 3, 14, 77))->Name;
			TestFalse(FString::Printf(TEXT("Named (%s / %s)"), *RareName, *LegendName), RareName.IsEmpty() || LegendName.IsEmpty());
			const FSimCardDef* RareDef = Content.FindCard(AtSix.Deck[0]);
			const FSimCardDef* LegendDef = Content.FindCard(SimCardGen::InstanceId(Sunder, 3, 14, 77));
			if (RareDef && LegendDef && TestEqual(TEXT("Rare has two tier lines"), RareDef->TierLines.Num(), 2))
			{
				TestEqual(TEXT("Same Uncommon line"), RareDef->TierLines[0].Text, LegendDef->TierLines[0].Text);
				TestEqual(TEXT("Same Rare line"), RareDef->TierLines[1].Text, LegendDef->TierLines[1].Text);
			}
		}
	}

	// Template tiers ("deckTiers") apply at build.
	FSimUnitTemplate Tiered = *Content.FindUnit(FName(TEXT("warlord_warrior")));
	Tiered.DeckTiers.Add(FName(TEXT("provoke")), 2);
	Tiered.DeckTiers.Add(Sunder, 1);
	FSimUnit Built;
	if (DeckTestBuild(*this, Content, TEXT("warlord_warrior"), Built))
	{
		TArray<FString> Errors;
		FSimUnitFactory::Build(Content, Tiered, SimFormulas::RareUnlockLevel, Built, Errors);
		TestEqual(TEXT("deckTiers: Rare Provoke"), Built.CardTier(*Content.FindCard(Built.Deck[Content.FindCard(FName(TEXT("provoke")))->Number - 1])), 2);
		TestEqual(TEXT("deckTiers: Uncommon Sunder"), Built.CardTier(*Content.FindCard(Built.Deck[0])), 1);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckRollTest, "Adventuring.Sim.Deck.CreationRoll", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckRollTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!DeckTestLoadContent(*this, Content))
	{
		return false;
	}
	FSimUnit A;
	FSimUnit B;
	if (!DeckTestBuild(*this, Content, TEXT("berserker_warrior"), A) || !DeckTestBuild(*this, Content, TEXT("berserker_warrior"), B))
	{
		return false;
	}
	// Every tier unlocked, so the roll's upgrades show (a level 1 hero plays them all as Commons).
	A.Level = SimFormulas::LegendaryUnlockLevel;
	B.Level = SimFormulas::LegendaryUnlockLevel;
	FSimRng RngA(7);
	FSimRng RngB(7);
	FSimUnitFactory::RollDeckTiers(Content, A, RngA);
	FSimUnitFactory::RollDeckTiers(Content, B, RngB);
	TestTrue(TEXT("Same seed, same deck"), A.Deck == B.Deck);
	TestEqual(TEXT("Still 25 cards"), A.Deck.Num(), SimFormulas::DeckSlots);
	TSet<FName> Unique;
	for (const FName CardId : A.Deck)
	{
		Unique.Add(CardId);
	}
	TestEqual(TEXT("Still singleton"), Unique.Num(), SimFormulas::DeckSlots);

	// About half of the slots roll above Common at Luck +1 (10+ on a d20 + 1): check it isn't all or none.
	int32 Upgraded = 0;
	for (const FName CardId : A.Deck)
	{
		Upgraded += A.CardTier(*Content.FindCard(CardId)) > 0 ? 1 : 0;
	}
	TestTrue(FString::Printf(TEXT("Some slots upgrade (%d of 25)"), Upgraded), Upgraded >= 5 && Upgraded <= 22);

	// The full roll can also swap cards within a slot, never to one the hero's gear can't use.
	int32 Changed = 0;
	for (int32 Seed = 1; Seed <= 20; ++Seed)
	{
		FSimUnit Guardian;
		FSimUnit Plain;
		if (!DeckTestBuild(*this, Content, TEXT("guardian_warrior"), Guardian) || !DeckTestBuild(*this, Content, TEXT("guardian_warrior"), Plain))
		{
			return false;
		}
		FSimRng Rng(Seed);
		FSimUnitFactory::RollStartingDeck(Content, Guardian, Rng);
		TestFalse(TEXT("Rolled Guardian never gets Reaping Arc (needs a heavy weapon)"), Guardian.Deck.Contains(FName(TEXT("reaping_arc"))));
		TSet<FName> Seen;
		for (int32 Index = 0; Index < Guardian.Deck.Num(); ++Index)
		{
			const FSimCardDef* Card = Content.FindCard(Guardian.Deck[Index]);
			const FSimCardDef* Base = Card && !Card->VariantOf.IsNone() ? Content.FindCard(Card->VariantOf) : Card;
			TestTrue(TEXT("Rolled card sits in its own slot's band"), Base && SimFormulas::SlotBand(Base->Number) == SimFormulas::SlotBand(Index + 1));
			Seen.Add(Guardian.Deck[Index]);
			Changed += (Base && Base->Id != Plain.Deck[Index]) ? 1 : 0;
		}
		TestEqual(TEXT("Rolled deck is singleton"), Seen.Num(), SimFormulas::DeckSlots);
	}
	TestTrue(FString::Printf(TEXT("The roll swaps some cards (%d slots over 20 heroes)"), Changed), Changed > 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckPlayTest, "Adventuring.Sim.Deck.TiersInPlay", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckPlayTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!DeckTestLoadContent(*this, Content))
	{
		return false;
	}
	for (int32 Tier = 0; Tier <= 2; Tier += 2)
	{
		FSimState State;
		FString Error;
		TArray<FString> Rows = { TEXT("........."), TEXT("........."), TEXT(".........") };
		if (!FSimGrid::FromAscii(Rows, State.Grid, Error))
		{
			AddError(Error);
			return false;
		}
		State.SeedRng(3);
		FSimUnit Warrior;
		FSimUnit Brute;
		if (!DeckTestBuild(*this, Content, TEXT("berserker_warrior"), Warrior) || !DeckTestBuild(*this, Content, TEXT("guardian_warrior"), Brute))
		{
			return false;
		}
		Warrior.Team = ESimTeam::Party;
		Warrior.Position = FIntPoint(1, 1);
		Brute.Team = ESimTeam::Enemy;
		Brute.Position = FIntPoint(2, 1);
		const int32 WarriorId = State.AddUnit(Warrior, Error);
		const int32 BruteId = State.AddUnit(Brute, Error);
		State.bCombatStarted = true;
		State.Round = 1;
		State.InitiativeOrder = { WarriorId, BruteId };
		State.GroupStart = 0;
		State.GroupEnd = 1;
		FSimUnit* W = State.FindUnit(WarriorId);
		W->Budget = FSimTurnBudget();
		W->Budget.MoveLeft = W->Stats.Speed;
		const FName ShoveId = SimCardGen::CardForTier(Content, FName(TEXT("shove")), Tier, 12, 0);
		W->Hand = { ShoveId, FName(TEXT("war_cry")) };

		// Shove has no dice: the Uncommon line pushes about 1.4 m further at quality 12, and a Rare keeps that line.
		TArray<FSimEvent> Events;
		if (!TestTrue(TEXT("Play Shove"), SimCombat::ApplyCommand(State, Content, FSimCommand::MakePlayCard(WarriorId, ShoveId, BruteId, FSimPos::Unset()), Events, Error)))
		{
			AddError(Error);
			return false;
		}
		const double Push = 3.0 + (Tier >= 1 ? SimCardGen::TierMetres(1, 12) : 0.0);
		TestEqual(FString::Printf(TEXT("Shove at tier %d pushes %.1f m"), Tier, Push), State.FindUnit(BruteId)->Position.X - FSimPos(FIntPoint(2, 1)).X, Push, 0.06);

		// War Cry: Emboldened for 2 turns.
		Events.Reset();
		State.FindUnit(WarriorId)->Budget.bBonusUsed = false;
		if (TestTrue(TEXT("Play War Cry"), SimCombat::ApplyCommand(State, Content, FSimCommand::MakePlayCard(WarriorId, FName(TEXT("war_cry")), WarriorId, FSimPos::Unset()), Events, Error)))
		{
			const FSimStatusInstance* Bold = State.FindUnit(WarriorId)->FindStatus(ESimStatus::Emboldened);
			if (TestNotNull(TEXT("Emboldened"), Bold))
			{
				TestEqual(TEXT("For 2 turns"), Bold->Duration, 2);
			}
		}
		else
		{
			AddError(Error);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckPoolsTest, "Adventuring.Sim.Deck.ClassPools", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckPoolsTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!DeckTestLoadContent(*this, Content))
	{
		return false;
	}
	// Every class with a base deck has a pool of at least 100 Commons, 4 or more for each of the 25 slots
	// (a third subclass adds a fifth card to the slots it swaps with new cards).
	for (const TPair<FName, FSimClassDef>& Class : Content.Classes)
	{
		if (Class.Value.BaseDeck.Num() == 0)
		{
			continue;
		}
		TArray<int32> PerSlot;
		PerSlot.Init(0, SimFormulas::DeckSlots + 1);
		int32 Commons = 0;
		for (const TPair<FName, FSimCardDef>& Card : Content.Cards)
		{
			if (Card.Value.Pool == Class.Key && SimFormulas::RarityTier(Card.Value.Rarity) <= 0 && Card.Value.VariantOf.IsNone())
			{
				++Commons;
				TestTrue(FString::Printf(TEXT("%s has a slot number"), *Card.Key.ToString()), Card.Value.Number >= 1 && Card.Value.Number <= SimFormulas::DeckSlots);
				if (Card.Value.Number >= 1 && Card.Value.Number <= SimFormulas::DeckSlots)
				{
					++PerSlot[Card.Value.Number];
				}
			}
		}
		TestTrue(FString::Printf(TEXT("%s has at least 100 Commons"), *Class.Key.ToString()), Commons >= 4 * SimFormulas::DeckSlots);
		for (int32 Slot = 1; Slot <= SimFormulas::DeckSlots; ++Slot)
		{
			TestTrue(FString::Printf(TEXT("%s slot %d has 4 or more"), *Class.Key.ToString(), Slot), PerSlot[Slot] >= 4);
		}
	}

	// Every class hero builds a full deck from its base deck and subclass alternates.
	for (const TCHAR* Hero : { TEXT("guardian_warrior"), TEXT("berserker_warrior"), TEXT("assassin_rogue"), TEXT("marksman_rogue"),
		TEXT("mender_cleric"), TEXT("zealot_cleric"), TEXT("evoker_magus"), TEXT("enchanter_magus"),
		TEXT("warlord_warrior"), TEXT("trickster_rogue"), TEXT("oracle_cleric") })
	{
		FSimUnit Unit;
		if (DeckTestBuild(*this, Content, Hero, Unit))
		{
			TestEqual(FString::Printf(TEXT("%s deck"), Hero), Unit.Deck.Num(), SimFormulas::DeckSlots);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckGeneratorTest, "Adventuring.Sim.Deck.Generator", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckGeneratorTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!DeckTestLoadContent(*this, Content))
	{
		return false;
	}
	FName Base;
	int32 Tier = 0;
	int32 Quality = 0;
	int32 Seed = 0;
	TestTrue(TEXT("Parse an instance id"), SimCardGen::ParseInstanceId(FName(TEXT("sunder~2.14.3071")), Base, Tier, Quality, Seed));
	TestTrue(TEXT("Parsed parts"), Base == FName(TEXT("sunder")) && Tier == 2 && Quality == 14 && Seed == 3071);
	TestFalse(TEXT("A plain id isn't an instance"), SimCardGen::ParseInstanceId(FName(TEXT("sunder")), Base, Tier, Quality, Seed));
	TestFalse(TEXT("Tier 4 isn't a tier"), SimCardGen::ParseInstanceId(FName(TEXT("sunder~4.10.1")), Base, Tier, Quality, Seed));
	TestNull(TEXT("Unknown base"), Content.FindCard(FName(TEXT("no_such_card~2.10.1"))));
	TestNull(TEXT("Bad parts"), Content.FindCard(FName(TEXT("sunder~2.x.1"))));

	// Quality is the Uncommon line's variance, continuous: 0.8 to 1.3 of a step plus 0 to 1.5 flat; higher tiers keep that line.
	TestEqual(TEXT("Common adds nothing"), SimCardGen::TierStepScale(0, 100), 0.0);
	TestTrue(TEXT("Uncommon lowest: 0.8 of a step"), FMath::IsNearlyEqual(SimCardGen::TierStepScale(1, 1), 0.8));
	TestTrue(TEXT("Uncommon at 100: 1.3 of a step"), FMath::IsNearlyEqual(SimCardGen::TierStepScale(1, 100), 1.3));
	TestTrue(TEXT("Uncommon lowest: no flat"), FMath::IsNearlyEqual(SimCardGen::TierFlat(1, 1), 0.0));
	TestTrue(TEXT("Uncommon at 100: 1.5 flat"), FMath::IsNearlyEqual(SimCardGen::TierFlat(1, 100), 1.5));
	TestTrue(TEXT("Every quality point counts"), SimCardGen::TierFlat(1, 41) > SimCardGen::TierFlat(1, 40));
	TestTrue(TEXT("Legendary keeps the Uncommon flat"), FMath::IsNearlyEqual(SimCardGen::TierFlat(3, 70), SimCardGen::TierFlat(1, 70)));
	TestEqual(TEXT("No-dice cards: +2 at top quality"), SimCardGen::TierNonDiceSteps(1, SimCardGen::QualityTop), 2);
	TArray<FString> RareNames;
	TArray<FString> LegendNames;
	SimCardGen::AllModifierNames(RareNames, LegendNames);
	TestTrue(TEXT("The Legendary pool is smaller than the Rare pool"), LegendNames.Num() > 0 && LegendNames.Num() < RareNames.Num());
	TMap<FString, int32> RareSeen;
	TMap<FString, int32> LegendSeen;

	// Every Common of every class generates at every tier; riders of a lower tier lead a higher one's.
	int32 Built = 0;
	for (const TPair<FName, FSimCardDef>& Pair : Content.Cards)
	{
		const FSimCardDef& Card = Pair.Value;
		if (Card.Number <= 0 || !Card.VariantOf.IsNone() || Card.Rarity != FName(TEXT("Common")))
		{
			continue;
		}
		for (int32 Try = 0; Try < 3; ++Try)
		{
			const int32 TrySeed = Try * 131 + 7;
			const FSimCardDef* Rare = Content.FindCard(SimCardGen::CardForTier(Content, Card.Id, 2, 10 + Try * 4, TrySeed));
			const FSimCardDef* Legend = Content.FindCard(SimCardGen::CardForTier(Content, Card.Id, 3, 10 + Try * 4, TrySeed));
			if (!TestNotNull(*FString::Printf(TEXT("%s Rare"), *Card.Id.ToString()), Rare) || !TestNotNull(*FString::Printf(TEXT("%s Legendary"), *Card.Id.ToString()), Legend))
			{
				return false;
			}
			++Built;
			TestEqual(*FString::Printf(TEXT("%s keeps its slot"), *Card.Id.ToString()), Legend->Number, Card.Number);
			// Generated Legendaries (no hand-written tier under them) start with the Rare's rider.
			if (!Content.FindVariant(Card.Id, 1) && !Content.FindVariant(Card.Id, 2) && !Content.FindVariant(Card.Id, 3)
				&& !Content.AuthoredRarity.Contains(Card.Id)) // a card's own Rares and Legendary: DeckRework.CardRarityOptions
			{
				TestTrue(*FString::Printf(TEXT("%s costs at most its Common"), *Card.Id.ToString()), Legend->Cost <= Card.Cost && Legend->Cost >= 0);
				const FString RarePrefix = Rare->Name.Left(Rare->Name.Len() - Card.Name.Len());
				TestTrue(*FString::Printf(TEXT("%s: %s leads %s"), *Card.Id.ToString(), *Rare->Name, *Legend->Name), Legend->Name.StartsWith(RarePrefix));
				// Four rules lines on a Legendary: the Common's text, then one line per tier, each non-empty.
				if (TestEqual(*FString::Printf(TEXT("%s: Rare has 2 tier lines"), *Card.Id.ToString()), Rare->TierLines.Num(), 2)
					&& TestEqual(*FString::Printf(TEXT("%s: Legendary has 3 tier lines"), *Card.Id.ToString()), Legend->TierLines.Num(), 3))
				{
					for (int32 Line = 0; Line < 2; ++Line)
					{
						TestEqual(*FString::Printf(TEXT("%s: Legendary repeats the Rare's line %d"), *Card.Id.ToString(), Line + 1),
							Legend->TierLines[Line].Text, Rare->TierLines[Line].Text);
					}
					for (const FSimCardTierLine& Line : Legend->TierLines)
					{
						TestFalse(*FString::Printf(TEXT("%s: tier %d line has text"), *Card.Id.ToString(), Line.Tier), Line.Text.IsEmpty());
					}
					RareSeen.FindOrAdd(Legend->TierLines[1].Modifier) += 1;
					LegendSeen.FindOrAdd(Legend->TierLines[2].Modifier) += 1;
				}
				TestFalse(*FString::Printf(TEXT("%s: Legendary flavor"), *Card.Id.ToString()), Legend->Flavor.IsEmpty());
			}
		}
	}
	TestTrue(FString::Printf(TEXT("Built %d cards"), Built), Built >= 300);
	// Across the pools most of each modifier pool comes up (a card only gets the modifiers that fit it).
	TestTrue(FString::Printf(TEXT("Rare modifiers seen: %d of %d"), RareSeen.Num(), RareNames.Num()), RareSeen.Num() >= RareNames.Num() - 4);
	TestTrue(FString::Printf(TEXT("Legendary modifiers seen: %d of %d"), LegendSeen.Num(), LegendNames.Num()), LegendSeen.Num() >= LegendNames.Num() - 2);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
