// Adventuring - automation tests for campaign state between fights: carried HP, injuries, rests and the utility hand.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimCampaign.h"
#include "SimCardDefs.h"
#include "SimCombat.h"
#include "SimFightRunner.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimController.h"
#include "SimState.h"
#include "SimUnit.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	bool CampaignLoadContent(FAutomationTestBase& Test, FSimContent& OutContent)
	{
		TArray<FString> Errors;
		const bool bLoaded = FSimContentLoader::LoadFromDirectory(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")), OutContent, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return bLoaded;
	}

	const TCHAR* const CampaignScenario = TEXT("bandit_ambush_l1");

	TArray<FName> CampaignParty()
	{
		return { FName(TEXT("guardian_warrior")), FName(TEXT("mender_cleric")), FName(TEXT("assassin_rogue")), FName(TEXT("evoker_magus")) };
	}

	TArray<FName> FakeUtilityDeck(int32 Count)
	{
		TArray<FName> Deck;
		for (int32 Index = 0; Index < Count; ++Index)
		{
			Deck.Add(FName(*FString::Printf(TEXT("utility_%d"), Index)));
		}
		return Deck;
	}

	/** The fight's hero units in order. */
	TArray<FSimUnit*> HeroUnits(FSimState& State)
	{
		TArray<FSimUnit*> Units;
		for (FSimUnit& Unit : State.Units)
		{
			if (Unit.bHero && Unit.Team == ESimTeam::Party && !Unit.bIllusion)
			{
				Units.Add(&Unit);
			}
		}
		return Units;
	}

	bool BuildCampaignFight(FAutomationTestBase& Test, const FSimContent& Content, const FSimPartyState& Party,
		const FSimCampaignRules& Rules, FSimState& OutState)
	{
		TArray<FString> Errors;
		if (!FSimScenarioBuilder::Build(Content, FName(CampaignScenario), 5, Party.LivingTemplateIds(), OutState, Errors))
		{
			for (const FString& Error : Errors) { Test.AddError(Error); }
			return false;
		}
		FString Error;
		if (!SimCampaign::ApplyToFight(Party, Rules, OutState, Error))
		{
			Test.AddError(Error);
			return false;
		}
		return true;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCampaignUtilityHandTest, "Adventuring.Sim.Campaign.UtilityHand", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCampaignUtilityHandTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!CampaignLoadContent(*this, Content)) { return false; }

	FSimCampaignRules Rules;
	FSimPartyState Party;
	TArray<FString> Errors;
	const TArray<FName> Heroes = { FName(TEXT("guardian_warrior")), FName(TEXT("enchanter_magus")) };
	TestTrue(TEXT("party created"), SimCampaign::CreateParty(Content, Heroes, 1, 3, 4, Rules, Party, Errors));
	for (const FString& Error : Errors) { AddError(Error); }
	if (Party.Heroes.Num() != 2) { return false; }

	TestEqual(TEXT("no utility deck yet, so no hand"), Party.Heroes[0].UtilityHand.Num(), 0);
	for (FSimHeroState& Hero : Party.Heroes)
	{
		Hero.UtilityDeck = FakeUtilityDeck(12);
	}
	SimCampaign::StartDay(Party, Rules);
	TestEqual(TEXT("5 cards at the start of the day"), Party.Heroes[0].UtilityHand.Num(), 5);
	TestEqual(TEXT("the gnome Enchanter is a Tinkerer: 6 cards"), Party.Heroes[1].UtilityHand.Num(), 6);
	TestEqual(TEXT("the rest stays in the draw pile"), Party.Heroes[0].UtilityDraw.Num(), 7);

	FString Error;
	TestTrue(TEXT("first short rest"), SimCampaign::ShortRest(Party, Rules, Error));
	TestEqual(TEXT("a short rest draws 1"), Party.Heroes[0].UtilityHand.Num(), 6);
	TestTrue(TEXT("second short rest"), SimCampaign::ShortRest(Party, Rules, Error));
	TestEqual(TEXT("and 1 more"), Party.Heroes[0].UtilityHand.Num(), 7);
	TestFalse(TEXT("a third short rest is refused"), SimCampaign::ShortRest(Party, Rules, Error));
	TestEqual(TEXT("the refused rest draws nothing"), Party.Heroes[0].UtilityHand.Num(), 7);

	// Played cards go to the discard; camp reshuffles everything and deals a fresh hand.
	FSimHeroState& Guardian = Party.Heroes[0];
	Guardian.UtilityDiscard.Add(Guardian.UtilityHand.Pop());
	SimCampaign::Camp(Party, Rules);
	TestEqual(TEXT("camp starts day 2"), Party.Day, 2);
	TestEqual(TEXT("short rests reset"), Party.ShortRestsToday, 0);
	TestEqual(TEXT("camp cost 1 supply per hero"), Party.Supplies, 2);
	TestEqual(TEXT("a fresh 5-card hand"), Guardian.UtilityHand.Num(), 5);
	TestEqual(TEXT("every other card back in the draw pile"), Guardian.UtilityDraw.Num(), 7);
	TestEqual(TEXT("discard emptied"), Guardian.UtilityDiscard.Num(), 0);

	// Drawing past the draw pile reshuffles the discard; past the hand limit cards are lost to the discard.
	FSimRng Rng(9, 1);
	FSimHeroState Small;
	Small.UtilityDeck = FakeUtilityDeck(3);
	Small.UtilityDiscard = Small.UtilityDeck;
	SimCampaign::DrawUtility(Small, 2, Rules, Rng);
	TestEqual(TEXT("drew from the reshuffled discard"), Small.UtilityHand.Num(), 2);
	TestEqual(TEXT("one card left to draw"), Small.UtilityDraw.Num(), 1);

	// Same seed, same hands.
	FSimPartyState Again;
	SimCampaign::CreateParty(Content, Heroes, 1, 3, 4, Rules, Again, Errors);
	for (FSimHeroState& Hero : Again.Heroes)
	{
		Hero.UtilityDeck = FakeUtilityDeck(12);
	}
	FSimPartyState Fresh;
	SimCampaign::CreateParty(Content, Heroes, 1, 3, 4, Rules, Fresh, Errors);
	for (FSimHeroState& Hero : Fresh.Heroes)
	{
		Hero.UtilityDeck = FakeUtilityDeck(12);
	}
	SimCampaign::StartDay(Again, Rules);
	SimCampaign::StartDay(Fresh, Rules);
	TestTrue(TEXT("utility shuffles replay from the seed"), Again.Heroes[0].UtilityHand == Fresh.Heroes[0].UtilityHand);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCampaignCarryTest, "Adventuring.Sim.Campaign.CarryIntoFight", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCampaignCarryTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!CampaignLoadContent(*this, Content)) { return false; }

	FSimCampaignRules Rules;
	Rules.CarriedResources.Add(FName(TEXT("Mana")));
	FSimPartyState Party;
	TArray<FString> Errors;
	if (!SimCampaign::CreateParty(Content, CampaignParty(), 1, 1, 10, Rules, Party, Errors))
	{
		for (const FString& Error : Errors) { AddError(Error); }
		return false;
	}

	FSimHeroState& Guardian = Party.Heroes[0];
	FSimHeroState& Evoker = Party.Heroes[3];
	TestTrue(TEXT("the Guardian has HP"), Guardian.BaseMaxHP > 10);
	Guardian.Injuries = 2;
	Guardian.HP = 7;
	Evoker.ResourceCurrent = 2;

	FSimState State;
	if (!BuildCampaignFight(*this, Content, Party, Rules, State)) { return false; }
	TArray<FSimUnit*> Units = HeroUnits(State);
	if (Units.Num() != 4) { AddError(TEXT("expected 4 heroes")); return false; }

	TestEqual(TEXT("two injuries take 20% of max HP"), Units[0]->Stats.MaxHP, Guardian.BaseMaxHP - Guardian.BaseMaxHP * 20 / 100);
	TestEqual(TEXT("carried HP"), Units[0]->HP, 7);
	TestEqual(TEXT("an unhurt hero starts full"), Units[1]->HP, Units[1]->Stats.MaxHP);

	TArray<FSimEvent> Events;
	SimCombat::StartCombat(State, Content, Events);
	// StartCombat opens round 1, which may already give the Evoker its turn's Mana regen.
	const FSimUnit& CarriedEvoker = *HeroUnits(State)[3];
	TestTrue(TEXT("carried Mana survives StartCombat"), CarriedEvoker.ResourceCurrent >= 2
		&& CarriedEvoker.ResourceCurrent <= 2 + CarriedEvoker.ResourcePerTurn && CarriedEvoker.ResourceCurrent < CarriedEvoker.ResourceMax);
	TestEqual(TEXT("Fury still starts at the class value"), HeroUnits(State)[0]->ResourceCurrent, 0);

	// Without the carry rule Mana starts full as before.
	FSimCampaignRules NoCarry;
	FSimState Plain;
	if (!BuildCampaignFight(*this, Content, Party, NoCarry, Plain)) { return false; }
	SimCombat::StartCombat(Plain, Content, Events);
	TestEqual(TEXT("Mana starts full when it doesn't carry"), HeroUnits(Plain)[3]->ResourceCurrent, HeroUnits(Plain)[3]->ResourceMax);

	// A dead hero sits out: the fight is built from the living.
	Party.Heroes[2].bDead = true;
	FSimState WithoutRogue;
	if (!BuildCampaignFight(*this, Content, Party, Rules, WithoutRogue)) { return false; }
	TestEqual(TEXT("three heroes when one is dead"), HeroUnits(WithoutRogue).Num(), 3);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCampaignAfterFightTest, "Adventuring.Sim.Campaign.AfterFight", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCampaignAfterFightTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!CampaignLoadContent(*this, Content)) { return false; }

	FSimCampaignRules Rules;
	FSimPartyState Party;
	TArray<FString> Errors;
	if (!SimCampaign::CreateParty(Content, CampaignParty(), 1, 1, 10, Rules, Party, Errors)) { return false; }
	Party.Heroes[3].Injuries = Rules.InjuryLimit;

	FSimState State;
	if (!BuildCampaignFight(*this, Content, Party, Rules, State)) { return false; }
	TArray<FSimUnit*> Units = HeroUnits(State);
	Units[0]->HP = 9;
	Units[1]->HP = 0;
	Units[3]->HP = 0;

	const FSimAfterFight After = SimCampaign::ReadFromFight(Party, Rules, State, ESimTeam::Party);
	TestEqual(TEXT("HP comes back from the fight"), Party.Heroes[0].HP, 9);
	TestEqual(TEXT("two heroes went down"), After.Downed.Num(), 2);
	TestTrue(TEXT("the Mender is back up on 1 HP"), Party.Heroes[1].IsAlive() && Party.Heroes[1].HP == 1);
	TestEqual(TEXT("with an injury"), Party.Heroes[1].Injuries, 1);
	TestTrue(TEXT("the Evoker was at the injury limit and died"), Party.Heroes[3].bDead);
	TestEqual(TEXT("one death"), After.Died.Num(), 1);
	TestEqual(TEXT("three left"), Party.CountLiving(), 3);

	FString Error;
	TestTrue(TEXT("short rest"), SimCampaign::ShortRest(Party, Rules, Error));
	const int32 MenderMax = Party.Heroes[1].MaxHP(Rules);
	TestEqual(TEXT("a short rest heals 25% of max"), Party.Heroes[1].HP, 1 + (MenderMax * 25 + 99) / 100);
	TestEqual(TEXT("the dead stay dead"), Party.Heroes[3].HP, 0);

	SimCampaign::Camp(Party, Rules);
	TestEqual(TEXT("camp heals fully"), Party.Heroes[1].HP, Party.Heroes[1].MaxHP(Rules));
	TestEqual(TEXT("and heals an injury"), Party.Heroes[1].Injuries, 0);

	// A camp without supplies heals half and leaves injuries.
	Party.Heroes[0].Injuries = 1;
	Party.Heroes[0].HP = 1;
	Party.Supplies = 0;
	SimCampaign::Camp(Party, Rules);
	TestEqual(TEXT("hungry camp keeps the injury"), Party.Heroes[0].Injuries, 1);
	TestEqual(TEXT("hungry camp heals half"), Party.Heroes[0].HP, 1 + (Party.Heroes[0].MaxHP(Rules) * 50 + 99) / 100);

	// A lost fight kills everyone in it.
	FSimState Lost;
	if (!BuildCampaignFight(*this, Content, Party, Rules, Lost)) { return false; }
	const FSimAfterFight Wipe = SimCampaign::ReadFromFight(Party, Rules, Lost, ESimTeam::Enemy);
	TestEqual(TEXT("everyone in a lost fight dies"), Wipe.Died.Num(), 3);
	TestTrue(TEXT("party wiped"), Party.IsWiped());
	TestFalse(TEXT("no rest for a wiped party"), SimCampaign::ShortRest(Party, Rules, Error));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCampaignRecoveryTest, "Adventuring.Sim.Campaign.AfterBattleAndDifficulty", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCampaignRecoveryTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!CampaignLoadContent(*this, Content)) { return false; }

	// Healing cards: ally and party heals count, an attack's self-heal rider doesn't.
	const FSimCardDef* Cure = Content.FindCard(FName(TEXT("cure_wounds")));
	const FSimCardDef* Circle = Content.FindCard(FName(TEXT("healing_circle")));
	const FSimCardDef* VitalStrike = Content.FindCard(FName(TEXT("vital_strike")));
	if (!Cure || !Circle || !VitalStrike) { AddError(TEXT("missing cleric cards")); return false; }
	TestTrue(TEXT("Cure Wounds heals"), SimCampaign::IsHealingCard(*Cure));
	TestTrue(TEXT("Healing Circle heals"), SimCampaign::IsHealingCard(*Circle));
	TestFalse(TEXT("Vital Strike only heals its player"), SimCampaign::IsHealingCard(*VitalStrike));

	FSimCampaignRules Rules;
	TestEqual(TEXT("prayers reveal cards by default"), Rules.AfterBattleCardSource, 3);
	Rules.AfterBattleCardSource = 0;
	FSimPartyState Party;
	TArray<FString> Errors;
	if (!SimCampaign::CreateParty(Content, CampaignParty(), 1, 2, 10, Rules, Party, Errors)) { return false; }

	FSimState Base;
	{
		FSimCampaignRules Plain = Rules;
		Plain.EnemiesRemoved = 0;
		if (!BuildCampaignFight(*this, Content, Party, Plain, Base)) { return false; }
	}
	FSimState State;
	if (!BuildCampaignFight(*this, Content, Party, Rules, State)) { return false; }
	auto CountEnemies = [](const FSimState& S, bool bMinions)
	{
		int32 Count = 0;
		for (const FSimUnit& Unit : S.Units)
		{
			Count += Unit.Team == ESimTeam::Enemy && (Unit.Tier == ESimTier::Minion) == bMinions ? 1 : 0;
		}
		return Count;
	};
	TestEqual(TEXT("campaign fights drop one regular enemy"), CountEnemies(State, false), CountEnemies(Base, false) - 1);
	TestEqual(TEXT("minions stay"), CountEnemies(State, true), CountEnemies(Base, true));

	TArray<FSimUnit*> Units = HeroUnits(State);
	Units[1]->Hand = { FName(TEXT("cure_wounds")), FName(TEXT("vital_strike")) };
	for (FSimUnit* Unit : Units)
	{
		Unit->HP = 3;
	}
	FSimAfterFight Lost = SimCampaign::ReadFromFight(Party, Rules, State, ESimTeam::Neutral);
	FSimPartyState Before = Party;
	FSimAfterFight Timeout = Lost;
	SimCampaign::AfterBattleHealing(Party, Rules, Content, State, Timeout);
	TestEqual(TEXT("no prayers without a win"), Timeout.RecoveryCards, 0);

	FSimAfterFight Won = Lost;
	Won.Winner = ESimTeam::Party;
	SimCampaign::AfterBattleHealing(Party, Rules, Content, State, Won);
	int32 HealingBasics = 0;
	for (const FName Basic : Units[1]->BasicActions)
	{
		const FSimCardDef* Card = Content.FindCard(Basic);
		HealingBasics += Card && SimCampaign::IsHealingCard(*Card) ? 1 : 0;
	}
	TestEqual(TEXT("the Mender plays its one healing card and its healing basic actions"), Won.RecoveryCards, 1 + HealingBasics);
	TestTrue(TEXT("and restores HP"), Won.RecoveryHP > 0);
	int32 Gained = 0;
	for (int32 Index = 0; Index < Party.Heroes.Num(); ++Index)
	{
		Gained += Party.Heroes[Index].HP - Before.Heroes[Index].HP;
	}
	TestEqual(TEXT("recovery HP matches the party's gain"), Gained, Won.RecoveryHP);

	// The whole deck plays every healing card in the draw and discard piles too.
	FSimCampaignRules WholeDeck = Rules;
	WholeDeck.AfterBattleCardSource = 2;
	int32 DeckHeals = 0;
	for (const TArray<FName>* Pile : { &Units[1]->Hand, &Units[1]->DrawPile, &Units[1]->DiscardPile })
	{
		for (const FName Id : *Pile)
		{
			const FSimCardDef* Card = Content.FindCard(Id);
			DeckHeals += Card && SimCampaign::IsHealingCard(*Card) ? 1 : 0;
		}
	}
	FSimPartyState Hurt = Before;
	FSimAfterFight Deck = Lost;
	Deck.Winner = ESimTeam::Party;
	SimCampaign::AfterBattleHealing(Hurt, WholeDeck, Content, State, Deck);
	TestEqual(TEXT("whole deck: every healing card plus the basics"), Deck.RecoveryCards, DeckHeals + HealingBasics);
	TestTrue(TEXT("whole deck heals at least as much"), Deck.RecoveryHP >= Won.RecoveryHP);

	// Reveal: level + rounds + Spirit modifier cards from the shuffled deck, cast up to level of the heals among them.
	{
		FSimCampaignRules Reveal = Rules;
		Reveal.AfterBattleCardSource = 3;
		FSimState Fight = State;
		Fight.Round = 5;
		FSimUnit* Mender = HeroUnits(Fight)[1];
		Mender->Deck.Init(FName(TEXT("cure_wounds")), 25);
		FSimPartyState P = Before;
		FSimAfterFight R = Lost;
		R.Winner = ESimTeam::Party;
		SimCampaign::AfterBattleHealing(P, Reveal, Content, Fight, R);
		const int32 Expected = FMath::Min(25, Mender->Level + 5 + Mender->Attributes.Modifier(Mender->GoverningAttribute) + SimFormulas::MenderRecoveryExtraCards);
		TestEqual(TEXT("reveals level + rounds + modifier, +2 for the Mender"), R.RecoveryRevealed, Expected);
		TestEqual(TEXT("casts up to its level"), R.RecoveryCards, Mender->Level);
		TestTrue(TEXT("and heals"), R.RecoveryHP > 0);

		// A deck with no heals reveals nothing worth casting.
		Mender->Deck.Init(FName(TEXT("vital_strike")), 25);
		FSimPartyState Q = Before;
		FSimAfterFight None2 = R;
		None2.RecoveryCards = 0;
		None2.RecoveryHP = 0;
		None2.RecoveryRevealed = 0;
		SimCampaign::AfterBattleHealing(Q, Reveal, Content, Fight, None2);
		TestEqual(TEXT("no heals revealed, nothing cast"), None2.RecoveryCards, 0);
	}

	// Two Clerics: only the leader prays, and the other adds 2 cards to its reveal.
	{
		FSimCampaignRules Reveal = Rules;
		Reveal.AfterBattleCardSource = 3;
		const TArray<FName> TwoClerics = { FName(TEXT("guardian_warrior")), FName(TEXT("mender_cleric")), FName(TEXT("zealot_cleric")), FName(TEXT("evoker_magus")) };
		FSimPartyState P;
		if (!SimCampaign::CreateParty(Content, TwoClerics, 1, 2, 10, Reveal, P, Errors)) { return false; }
		FSimState Fight;
		if (!BuildCampaignFight(*this, Content, P, Reveal, Fight)) { return false; }
		Fight.Round = 3;
		TArray<FSimUnit*> Two = HeroUnits(Fight);
		Two[1]->Deck.Init(FName(TEXT("cure_wounds")), 25);
		Two[2]->Deck.Init(FName(TEXT("cure_wounds")), 25);
		for (FSimHeroState& Hero : P.Heroes) { Hero.HP = 1; }
		FSimAfterFight R;
		R.Winner = ESimTeam::Party;
		SimCampaign::AfterBattleHealing(P, Reveal, Content, Fight, R);
		const FSimUnit& Lead = *Two[1];
		TestEqual(TEXT("one Cleric casts"), R.RecoveryCards, Lead.Level);
		TestEqual(TEXT("the other assists the reveal"), R.RecoveryRevealed,
			Lead.Level + 3 + Lead.Attributes.Modifier(Lead.GoverningAttribute) + Reveal.AfterBattleAssistCards + SimFormulas::MenderRecoveryExtraCards);

		Reveal.AfterBattleStacking = 0;
		FSimAfterFight Each;
		Each.Winner = ESimTeam::Party;
		SimCampaign::AfterBattleHealing(P, Reveal, Content, Fight, Each);
		TestEqual(TEXT("without the stacking rule both cast"), Each.RecoveryCards, Two[1]->Level + Two[2]->Level);
	}

	FSimCampaignRules Off = Rules;
	Off.bAfterBattleHealing = false;
	FSimAfterFight None = Lost;
	None.Winner = ESimTeam::Party;
	SimCampaign::AfterBattleHealing(Party, Off, Content, State, None);
	TestEqual(TEXT("the rule can be turned off"), None.RecoveryCards, 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCampaignGauntletTest, "Adventuring.Sim.Campaign.Gauntlet", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCampaignGauntletTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!CampaignLoadContent(*this, Content)) { return false; }

	FSimGauntletOptions Options;
	Options.Party = CampaignParty();
	Options.Scenarios = { FName(CampaignScenario), FName(CampaignScenario), FName(CampaignScenario) };
	Options.Seed = 4;
	Options.bShortRestBetween = false;

	FSimBasicAI PartyAI;
	FSimBasicAI EnemyAI;
	const FSimGauntletResult First = SimCampaign::RunGauntlet(Content, Options, PartyAI, EnemyAI);
	for (const FString& Error : First.Errors) { AddError(Error); }
	if (First.Fights.Num() == 0) { return false; }

	TestEqual(TEXT("the first fight starts at full HP"), First.Fights[0].PartyHPStart, First.Fights[0].PartyMaxHP);
	if (First.Fights.Num() > 1)
	{
		TestEqual(TEXT("the second fight starts where the first ended"), First.Fights[1].PartyHPStart, First.Fights[0].PartyHPEnd);
	}

	const FSimGauntletResult Second = SimCampaign::RunGauntlet(Content, Options, PartyAI, EnemyAI);
	TestEqual(TEXT("same seed, same fights"), Second.Fights.Num(), First.Fights.Num());
	for (int32 Index = 0; Index < FMath::Min(First.Fights.Num(), Second.Fights.Num()); ++Index)
	{
		TestEqual(TEXT("same HP after each fight"), Second.Fights[Index].PartyHPEnd, First.Fights[Index].PartyHPEnd);
	}

	Options.bShortRestBetween = true;
	const FSimGauntletResult Rested = SimCampaign::RunGauntlet(Content, Options, PartyAI, EnemyAI);
	if (Rested.Fights.Num() > 1 && Rested.Fights[0].RestAfter == 1)
	{
		TestTrue(TEXT("a short rest between fights heals"), Rested.Fights[1].PartyHPStart >= Rested.Fights[0].PartyHPEnd);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimCampaignPartySizeTest, "Adventuring.Sim.Campaign.PartySizeBudget", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimCampaignPartySizeTest::RunTest(const FString& Parameters)
{
	// The rule: regular enemies = round(4-hero count x party size / 4), halves up.
	TestEqual(TEXT("4 heroes keep the count"), SimCampaign::ScaledRegularEnemyCount(7, 4), 7);
	TestEqual(TEXT("unset keeps the count"), SimCampaign::ScaledRegularEnemyCount(7, 0), 7);
	TestEqual(TEXT("6 heroes: 7 x 1.5 = 10.5 -> 11"), SimCampaign::ScaledRegularEnemyCount(7, 6), 11);
	TestEqual(TEXT("5 heroes: 7 x 1.25 = 8.75 -> 9"), SimCampaign::ScaledRegularEnemyCount(7, 5), 9);
	TestEqual(TEXT("3 heroes: 7 x 0.75 = 5.25 -> 5"), SimCampaign::ScaledRegularEnemyCount(7, 3), 5);
	TestEqual(TEXT("6 heroes: 2 -> 3"), SimCampaign::ScaledRegularEnemyCount(2, 6), 3);
	TestEqual(TEXT("3 heroes: 1 x 0.75 rounds to 1"), SimCampaign::ScaledRegularEnemyCount(1, 3), 1);
	TestEqual(TEXT("no regulars stay none"), SimCampaign::ScaledRegularEnemyCount(0, 6), 0);

	FSimContent Content;
	if (!CampaignLoadContent(*this, Content)) { return false; }

	TArray<FName> Six = CampaignParty();
	Six.Add(FName(TEXT("marksman_rogue")));
	Six.Add(FName(TEXT("enchanter_magus")));
	const FName Boss(TEXT("bandit_captain_l1"));

	// Six heroes fit a 4-spot scenario: the scenario's own spots first (give or take the lineup's loosening), the extra
	// two on clear ground a body and a pace from them.
	{
		const FSimScenarioDef* Scenario = Content.FindScenario(Boss);
		if (!Scenario) { AddError(TEXT("missing bandit_captain_l1")); return false; }
		TArray<FSimPos> OwnSpots;
		for (const FSimPlacementDef& Placement : Scenario->Placements)
		{
			if (Placement.Team == ESimTeam::Party) { OwnSpots.Add(Placement.Position); }
		}
		FSimState State;
		TArray<FString> Errors;
		TestTrue(TEXT("6 heroes build on a 4-spot scenario"), FSimScenarioBuilder::Build(Content, Boss, 3, Six, State, Errors));
		for (const FString& Error : Errors) { AddError(Error); }
		const TArray<FSimUnit*> Heroes = HeroUnits(State);
		TestEqual(TEXT("six hero units"), Heroes.Num(), 6);
		const double Loose = FSimScenarioBuilder::LineupJitter + SimGeo::Epsilon;
		for (int32 Index = 0; Index < Heroes.Num(); ++Index)
		{
			TestEqual(TEXT("heroes in party order"), Heroes[Index]->TemplateId, Six[Index]);
			if (OwnSpots.IsValidIndex(Index))
			{
				TestTrue(TEXT("the first heroes keep the scenario's spots"), SimGeo::Distance(Heroes[Index]->Position, OwnSpots[Index]) <= Loose);
			}
			else
			{
				double Nearest = TNumericLimits<double>::Max();
				for (const FSimPos& Spot : OwnSpots) { Nearest = FMath::Min(Nearest, SimGeo::Distance(Spot, Heroes[Index]->Position)); }
				TestTrue(TEXT("added spots are a body and a pace from the scenario's"), Nearest >= 1.5 - Loose && Nearest <= 1.5 + Loose);
			}
		}
	}

	auto Count = [](const FSimState& State, TFunctionRef<bool(const FSimUnit&)> Pred)
	{
		int32 N = 0;
		for (const FSimUnit& Unit : State.Units) { N += Pred(Unit) ? 1 : 0; }
		return N;
	};
	auto Regular = [](const FSimUnit& Unit) { return SimCampaign::IsRegularEnemy(Unit); };
	auto Fixed = [](const FSimUnit& Unit) { return Unit.Team == ESimTeam::Enemy && (Unit.Tier == ESimTier::Boss || Unit.Tier == ESimTier::Elite); };

	auto BuildAt = [&](const TArray<FName>& Heroes, FName ScenarioId, int32 PartySize, FSimState& OutState)
	{
		FSimCampaignRules Rules;
		Rules.PartySize = PartySize;
		FSimPartyState Party;
		TArray<FString> Errors;
		if (!SimCampaign::CreateParty(Content, Heroes, 1, 2, 10, Rules, Party, Errors)
			|| !FSimScenarioBuilder::Build(Content, ScenarioId, 5, Party.LivingTemplateIds(), OutState, Errors))
		{
			for (const FString& Error : Errors) { AddError(Error); }
			return false;
		}
		FString Error;
		if (!SimCampaign::ApplyToFight(Party, Rules, OutState, Error))
		{
			AddError(Error);
			return false;
		}
		return true;
	};

	for (const FName ScenarioId : { FName(CampaignScenario), Boss, FName(TEXT("ogre_den_l1")) })
	{
		FSimState Unset, Four, SixState, Three;
		if (!BuildAt(CampaignParty(), ScenarioId, 0, Unset) || !BuildAt(CampaignParty(), ScenarioId, 4, Four)
			|| !BuildAt(Six, ScenarioId, 6, SixState) || !BuildAt(CampaignParty(), ScenarioId, 3, Three))
		{
			return false;
		}
		const FString Name = ScenarioId.ToString();
		// Party size 4 is the fight as it was: same units, same tiles, same order.
		TestEqual(*(Name + TEXT(": size 4 has the same units")), Four.Units.Num(), Unset.Units.Num());
		for (int32 Index = 0; Index < FMath::Min(Four.Units.Num(), Unset.Units.Num()); ++Index)
		{
			TestEqual(*(Name + TEXT(": size 4 same unit")), Four.Units[Index].TemplateId, Unset.Units[Index].TemplateId);
			TestEqual(*(Name + TEXT(": size 4 same tile")), Four.Units[Index].Position, Unset.Units[Index].Position);
		}
		const int32 Base = Count(Four, Regular);
		TestEqual(*(Name + TEXT(": 6 heroes scale the regulars")), Count(SixState, Regular), SimCampaign::ScaledRegularEnemyCount(Base, 6));
		TestEqual(*(Name + TEXT(": 3 heroes scale the regulars")), Count(Three, Regular), SimCampaign::ScaledRegularEnemyCount(Base, 3));
		TestEqual(*(Name + TEXT(": elites and bosses stay fixed at 6")), Count(SixState, Fixed), Count(Four, Fixed));
		TestEqual(*(Name + TEXT(": elites and bosses stay fixed at 3")), Count(Three, Fixed), Count(Four, Fixed));
		for (int32 Index = 0; Index < SixState.Units.Num(); ++Index)
		{
			const FSimUnit& Unit = SixState.Units[Index];
			TestTrue(*(Name + TEXT(": extra enemies on open ground")), SixState.Grid.IsCircleClear(Unit.Position, Unit.Radius));
			for (int32 Other = Index + 1; Other < SixState.Units.Num(); ++Other)
			{
				TestFalse(*(Name + TEXT(": nobody overlaps")), SimGeo::Overlaps(Unit.Position, Unit.Radius, SixState.Units[Other].Position, SixState.Units[Other].Radius));
			}
		}
	}

	// The gauntlet's default party size is the party's own, so a 4-hero run is unchanged by an explicit -PartySize=4.
	FSimGauntletOptions Options;
	Options.Party = CampaignParty();
	Options.Scenarios = { FName(CampaignScenario), Boss };
	Options.Seed = 7;
	FSimBasicAI PartyAI;
	FSimBasicAI EnemyAI;
	const FSimGauntletResult Default = SimCampaign::RunGauntlet(Content, Options, PartyAI, EnemyAI);
	Options.Rules.PartySize = 4;
	const FSimGauntletResult Explicit = SimCampaign::RunGauntlet(Content, Options, PartyAI, EnemyAI);
	for (const FString& Error : Default.Errors) { AddError(Error); }
	TestEqual(TEXT("size 4 = default: same fights"), Explicit.Fights.Num(), Default.Fights.Num());
	for (int32 Index = 0; Index < FMath::Min(Explicit.Fights.Num(), Default.Fights.Num()); ++Index)
	{
		TestEqual(TEXT("size 4 = default: same HP after each fight"), Explicit.Fights[Index].PartyHPEnd, Default.Fights[Index].PartyHPEnd);
		TestEqual(TEXT("size 4 = default: same rounds"), Explicit.Fights[Index].Rounds, Default.Fights[Index].Rounds);
	}

	Options.Party = Six;
	Options.Rules.PartySize = 0;
	const FSimGauntletResult SixRun = SimCampaign::RunGauntlet(Content, Options, PartyAI, EnemyAI);
	for (const FString& Error : SixRun.Errors) { AddError(Error); }
	TestTrue(TEXT("a 6-hero gauntlet plays"), SixRun.Fights.Num() > 0);
	if (SixRun.Fights.Num() > 0)
	{
		TestEqual(TEXT("six heroes go in"), SixRun.Fights[0].HeroesIn, 6);
	}
	return true;
}

#endif
