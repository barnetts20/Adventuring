// Adventuring - automation tests for card loot: booster packs, chests and class mastery (SimBooster).

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimBooster.h"
#include "SimCardDefs.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimDeckBuild.h"
#include "SimFormulas.h"
#include "SimRng.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	bool BoosterLoadContent(FAutomationTestBase& Test, FSimContent& OutContent)
	{
		TArray<FString> Errors;
		const bool bLoaded = FSimContentLoader::LoadFromDirectory(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")), OutContent, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return bLoaded;
	}

	SimBooster::FSimPackHero BoosterHero(const FSimContent& Content, const TCHAR* Subclass, int32 Luck, int32 Mastery)
	{
		SimBooster::FSimPackHero Hero;
		Hero.Subclass = FName(Subclass);
		Hero.Class = SimDeckBuild::ClassOf(Content, Hero.Subclass);
		Hero.LuckModifier = Luck;
		Hero.MasteryRank = Mastery;
		SimDeckBuild::DefaultSlots(Content, Hero.Subclass, Hero.Deck);
		return Hero;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimBoosterTablesTest, "Adventuring.Sim.Booster.Tables", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimBoosterTablesTest::RunTest(const FString& Parameters)
{
	// Pack shape: one Uncommon a hero, one Rare per two heroes (Sam: a party of 4 is 4 Uncommons and 2 Rares).
	TestEqual(TEXT("Party 4: 4 Uncommons"), SimBooster::PackUncommons(4), 4);
	TestEqual(TEXT("Party 4: 2 Rares"), SimBooster::PackRares(4), 2);
	TestEqual(TEXT("Party 1: 1 Rare"), SimBooster::PackRares(1), 1);
	TestEqual(TEXT("Party 5: 3 Rares"), SimBooster::PackRares(5), 3);
	TestEqual(TEXT("Party 6: 3 Rares"), SimBooster::PackRares(6), 3);
	TestEqual(TEXT("No party, no pack"), SimBooster::PackRares(0), 0);

	// Chest: Rare at the top 25%, 5 more a point of bonus.
	TestEqual(TEXT("Chest 75 Uncommon"), SimBooster::ChestTier(75, 0), 1);
	TestEqual(TEXT("Chest 76 Rare"), SimBooster::ChestTier(76, 0), 2);
	TestEqual(TEXT("Chest 71 at +1 Rare"), SimBooster::ChestTier(71, 1), 2);

	// Mastery counts finished campaigns (Sam, 2026-12-05): ranks at 1, 3 and 6.
	TestEqual(TEXT("Mastery 0 campaigns"), SimBooster::MasteryRank(0), 0);
	TestEqual(TEXT("Mastery 1 campaign"), SimBooster::MasteryRank(1), 1);
	TestEqual(TEXT("Mastery 2 campaigns"), SimBooster::MasteryRank(2), 1);
	TestEqual(TEXT("Mastery 3 campaigns"), SimBooster::MasteryRank(3), 2);
	TestEqual(TEXT("Mastery 6 campaigns"), SimBooster::MasteryRank(6), 3);
	TestEqual(TEXT("Mastery caps"), SimBooster::MasteryRank(500), SimBooster::MaxMasteryRank);
	TestEqual(TEXT("Next rank from 0"), SimBooster::CampaignsForNextRank(0), 1);
	TestEqual(TEXT("Next rank from 1"), SimBooster::CampaignsForNextRank(1), 3);
	TestEqual(TEXT("No next rank at the top"), SimBooster::CampaignsForNextRank(6), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimBoosterPackTest, "Adventuring.Sim.Booster.Packs", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimBoosterPackTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!BoosterLoadContent(*this, Content))
	{
		return false;
	}
	TArray<SimBooster::FSimPackHero> Party;
	for (const TCHAR* Subclass : { TEXT("guardian_warrior"), TEXT("assassin_rogue"), TEXT("mender_cleric"), TEXT("evoker_magus") })
	{
		Party.Add(BoosterHero(Content, Subclass, 0, 0));
	}

	// Shape: 4 Uncommons (one each) and 2 Rares (two different heroes), each card from its hero's class.
	FSimRng Rng(11);
	TArray<SimBooster::FSimPackCard> Pack;
	if (!TestTrue(TEXT("Pack opens"), SimBooster::OpenPack(Content, Party, Rng, Pack)))
	{
		return false;
	}
	TestEqual(TEXT("6 cards for 4 heroes"), Pack.Num(), 6);
	int32 ByTier[4] = {};
	TArray<int32> UncommonsPerHero;
	TArray<int32> RaresPerHero;
	UncommonsPerHero.Init(0, Party.Num());
	RaresPerHero.Init(0, Party.Num());
	for (const SimBooster::FSimPackCard& Card : Pack)
	{
		++ByTier[FMath::Clamp(Card.Tier, 0, 3)];
		(Card.Tier == 2 ? RaresPerHero : UncommonsPerHero)[Card.Hero] += 1;
		const FSimCardDef* Def = Content.FindCard(Card.CardId);
		if (TestNotNull(*FString::Printf(TEXT("%s builds"), *Card.CardId.ToString()), Def))
		{
			TestEqual(TEXT("Card from the hero's class"), Def->Pool, Party[Card.Hero].Class);
			TestEqual(TEXT("Card tier matches its pull"), SimFormulas::RarityTier(Def->Rarity), Card.Tier);
		}
	}
	TestEqual(TEXT("No Commons"), ByTier[0], 0);
	TestEqual(TEXT("4 Uncommons"), ByTier[1], 4);
	TestEqual(TEXT("2 Rares"), ByTier[2], 2);
	TestEqual(TEXT("No Legendaries"), ByTier[3], 0);
	for (int32 Hero = 0; Hero < Party.Num(); ++Hero)
	{
		TestEqual(FString::Printf(TEXT("Hero %d gets 1 Uncommon"), Hero), UncommonsPerHero[Hero], 1);
		TestTrue(FString::Printf(TEXT("Hero %d gets at most 1 Rare"), Hero), RaresPerHero[Hero] <= 1);
	}

	// Same seed, same pack.
	FSimRng Again(11);
	TArray<SimBooster::FSimPackCard> Same;
	SimBooster::OpenPack(Content, Party, Again, Same);
	bool bSame = Same.Num() == Pack.Num();
	for (int32 Index = 0; bSame && Index < Pack.Num(); ++Index)
	{
		bSame = Same[Index].CardId == Pack[Index].CardId && Same[Index].Hero == Pack[Index].Hero;
	}
	TestTrue(TEXT("Same seed, same pack"), bSame);

	// Over many packs: Rares spread evenly over the heroes, half the pulls from the hero's own deck.
	TArray<int32> Rares;
	Rares.Init(0, Party.Num());
	int32 FromDeck = 0;
	int32 Cards = 0;
	for (int32 Index = 0; Index < 2000; ++Index)
	{
		SimBooster::OpenPack(Content, Party, Rng, Pack);
		for (const SimBooster::FSimPackCard& Card : Pack)
		{
			++Cards;
			FromDeck += Card.bFromDeck ? 1 : 0;
			Rares[Card.Hero] += Card.Tier == 2 ? 1 : 0;
		}
	}
	for (int32 Hero = 0; Hero < Party.Num(); ++Hero)
	{
		TestTrue(FString::Printf(TEXT("Hero %d gets about half a Rare a pack (%d in 2000)"), Hero, Rares[Hero]), Rares[Hero] > 900 && Rares[Hero] < 1100);
	}
	const double DeckShare = static_cast<double>(FromDeck) / FMath::Max(1, Cards);
	TestTrue(FString::Printf(TEXT("About half the pulls from the hero's deck (%.3f)"), DeckShare), DeckShare > 0.45 && DeckShare < 0.55);

	// A party of 6: 6 Uncommons and 3 Rares, so a hero's share holds.
	TArray<SimBooster::FSimPackHero> Six = Party;
	Six.Add(BoosterHero(Content, TEXT("marksman_rogue"), 0, 0));
	Six.Add(BoosterHero(Content, TEXT("enchanter_magus"), 0, 0));
	SimBooster::OpenPack(Content, Six, Rng, Pack);
	TestEqual(TEXT("Party of 6: 9 cards"), Pack.Num(), 9);

	// A solo hero: 1 Uncommon and 1 Rare.
	TArray<SimBooster::FSimPackHero> Solo = { BoosterHero(Content, TEXT("guardian_warrior"), 0, 0) };
	SimBooster::OpenPack(Content, Solo, Rng, Pack);
	TestTrue(TEXT("Solo pack: an Uncommon and a Rare"), Pack.Num() == 2 && Pack[0].Tier == 1 && Pack[1].Tier == 2);

	// A chest: 3 different cards for one hero, Uncommon or Rare, Rare about a quarter of the time.
	TArray<SimBooster::FSimPackCard> Chest;
	int32 ChestCards = 0;
	int32 ChestRares = 0;
	for (int32 Index = 0; Index < 1000; ++Index)
	{
		if (!TestTrue(TEXT("Chest opens"), SimBooster::OpenChest(Content, Solo[0], Rng, Chest)))
		{
			return false;
		}
		TestEqual(TEXT("Chest: 3 choices"), Chest.Num(), SimBooster::ChestChoices);
		TSet<FName> Bases;
		for (const SimBooster::FSimPackCard& Card : Chest)
		{
			++ChestCards;
			ChestRares += Card.Tier == 2 ? 1 : 0;
			Bases.Add(Card.BaseId);
			if (Card.Tier < 1 || Card.Tier > 2)
			{
				AddError(FString::Printf(TEXT("Chest card at tier %d"), Card.Tier));
			}
		}
		if (Bases.Num() != Chest.Num())
		{
			AddError(TEXT("A chest offered the same card twice"));
		}
	}
	const double ChestRareShare = static_cast<double>(ChestRares) / FMath::Max(1, ChestCards);
	TestTrue(FString::Printf(TEXT("Chest Rares about 25%% (%.3f)"), ChestRareShare), ChestRareShare > 0.21 && ChestRareShare < 0.29);

	// Legendaries: only as singleton loot and the campaign reward.
	SimBooster::FSimPackCard Legend;
	if (TestTrue(TEXT("Legendary drop"), SimBooster::RollLegendary(Content, Solo[0], 0, Rng, Legend)))
	{
		TestEqual(TEXT("A Legendary drop is Legendary"), Legend.Tier, 3);
		const FSimCardDef* Def = Content.FindCard(Legend.CardId);
		TestTrue(TEXT("...and builds as one"), Def && SimFormulas::RarityTier(Def->Rarity) == 3);
	}
	TArray<SimBooster::FSimPackCard> Choices;
	TArray<SimBooster::FSimPackCard> RarePack;
	if (TestTrue(TEXT("Campaign reward"), SimBooster::CampaignReward(Content, Party, Rng, Choices, RarePack)))
	{
		TestEqual(TEXT("6 Legendaries to choose from"), Choices.Num(), SimBooster::RewardLegendaryChoices);
		TestEqual(TEXT("A Rare pack of 6"), RarePack.Num(), SimBooster::RewardRares);
		TSet<FName> Bases;
		TSet<int32> Heroes;
		for (const SimBooster::FSimPackCard& Card : Choices)
		{
			TestEqual(TEXT("Reward choice is Legendary"), Card.Tier, 3);
			Bases.Add(Card.BaseId);
			Heroes.Add(Card.Hero);
		}
		TestEqual(TEXT("No card offered twice"), Bases.Num(), Choices.Num());
		TestEqual(TEXT("Every hero has a Legendary to pick"), Heroes.Num(), Party.Num());
		for (const SimBooster::FSimPackCard& Card : RarePack)
		{
			TestEqual(TEXT("Rare pack card is Rare"), Card.Tier, 2);
		}
	}

	// Class pools: numbered Commons only.
	TArray<FName> Pool;
	SimBooster::ClassPool(Content, FName(TEXT("warrior")), Pool);
	TestTrue(FString::Printf(TEXT("Warrior pool has 100 or more (%d)"), Pool.Num()), Pool.Num() >= 100);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
