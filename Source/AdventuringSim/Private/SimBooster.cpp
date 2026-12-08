// Adventuring - headless rules core.

#include "SimBooster.h"

#include "SimCardGen.h"
#include "SimContent.h"
#include "SimFormulas.h"
#include "SimRng.h"

namespace
{
	/** Heroes in a random order, repeated as needed to deal Count cards round the party. */
	TArray<int32> DealOrder(int32 Heroes, int32 Count, FSimRng& Rng)
	{
		TArray<int32> Order;
		while (Order.Num() < Count && Heroes > 0)
		{
			TArray<int32> Round;
			for (int32 Index = 0; Index < Heroes; ++Index)
			{
				Round.Add(Index);
			}
			for (int32 Index = Round.Num() - 1; Index > 0; --Index)
			{
				Round.Swap(Index, Rng.RangeInclusive(0, Index));
			}
			for (const int32 Hero : Round)
			{
				if (Order.Num() < Count)
				{
					Order.Add(Hero);
				}
			}
		}
		return Order;
	}
}

int32 SimBooster::MasteryRank(int32 Campaigns)
{
	int32 Rank = 0;
	for (const int32 Needed : MasteryCampaigns)
	{
		Rank += Campaigns >= Needed ? 1 : 0;
	}
	return FMath::Min(Rank, MaxMasteryRank);
}

int32 SimBooster::CampaignsForNextRank(int32 Campaigns)
{
	for (const int32 Needed : MasteryCampaigns)
	{
		if (Campaigns < Needed)
		{
			return Needed;
		}
	}
	return 0;
}

int32 SimBooster::PackUncommons(int32 PartySize)
{
	return FMath::Max(0, PartySize) * UncommonsPerHero;
}

int32 SimBooster::PackRares(int32 PartySize)
{
	return PartySize > 0 ? (PartySize + HeroesPerRare - 1) / HeroesPerRare : 0;
}

int32 SimBooster::ChestTier(int32 Roll, int32 Bonus)
{
	return Roll > 100 - ChestRarePercent - SimFormulas::PercentPerPoint * Bonus ? 2 : 1;
}

int32 SimBooster::FSimPackHero::Bonus() const
{
	return LuckModifier + FMath::Clamp(MasteryRank, 0, MaxMasteryRank);
}

void SimBooster::ClassPool(const FSimContent& Content, FName Class, TArray<FName>& OutBaseIds)
{
	OutBaseIds.Reset();
	for (const TPair<FName, FSimCardDef>& Pair : Content.Cards)
	{
		const FSimCardDef& Card = Pair.Value;
		if (Card.Pool == Class && Card.VariantOf.IsNone() && SimFormulas::RarityTier(Card.Rarity) <= 0
			&& Card.Number >= 1 && Card.Number <= SimFormulas::DeckSlots)
		{
			OutBaseIds.Add(Card.Id);
		}
	}
	OutBaseIds.Sort([](const FName& A, const FName& B) { return A.LexicalLess(B); });
}

bool SimBooster::RollCard(const FSimContent& Content, const FSimPackHero& Hero, int32 HeroIndex, int32 Tier, ESimPullKind Kind,
	FSimRng& Rng, FSimPackCard& Out, const TArray<FName>* Avoid)
{
	TArray<FName> Pool;
	ClassPool(Content, Hero.Class, Pool);
	if (Avoid && Avoid->Num() < Pool.Num())
	{
		Pool.RemoveAll([Avoid](const FName& Id) { return Avoid->Contains(Id); });
	}
	if (Pool.Num() == 0)
	{
		return false;
	}
	// The hero's own deck, as Commons of this class (a mutated or upgraded card counts as its Common).
	TArray<FName> DeckBases;
	for (const FName CardId : Hero.Deck)
	{
		const FSimCardDef* Card = Content.FindCard(CardId);
		const FName BaseId = Card && !Card->VariantOf.IsNone() ? Card->VariantOf : CardId;
		if (Pool.Contains(BaseId))
		{
			DeckBases.Add(BaseId);
		}
	}

	Out = FSimPackCard();
	Out.Hero = HeroIndex;
	Out.Kind = Kind;
	Out.Tier = FMath::Clamp(Tier, 1, 3);
	Out.bFromDeck = DeckBases.Num() > 0 && Rng.RangeInclusive(1, 100) <= DeckBiasPercent;
	const TArray<FName>& From = Out.bFromDeck ? DeckBases : Pool;
	Out.BaseId = From[Rng.RangeInclusive(0, From.Num() - 1)];

	const SimCardGen::FSimCardDrop Drop = SimCardGen::RollDropAtTier(Rng, Out.Tier, Hero.Bonus());
	Out.Quality = Drop.Quality;
	Out.Seed = Drop.Seed;
	Out.CardId = SimCardGen::CardForTier(Content, Out.BaseId, Out.Tier, Out.Quality, Out.Seed);

	// A rare mutation: the copy fits another slot of its role band.
	if (Rng.RangeInclusive(1, 100) <= SimFormulas::DropMutationPercent)
	{
		const FSimCardDef* Base = Content.FindCard(Out.BaseId);
		const int32 Home = Base ? Base->Number : 0;
		TArray<int32> Slots;
		for (int32 Slot = 1; Slot <= SimFormulas::DeckSlots; ++Slot)
		{
			if (Slot != Home && SimFormulas::SlotBand(Slot) == SimFormulas::SlotBand(Home))
			{
				Slots.Add(Slot);
			}
		}
		if (Slots.Num() > 0)
		{
			Out.MutatedSlot = Slots[Rng.RangeInclusive(0, Slots.Num() - 1)];
		}
	}
	return !Out.CardId.IsNone();
}

bool SimBooster::OpenPack(const FSimContent& Content, const TArray<FSimPackHero>& Heroes, FSimRng& Rng, TArray<FSimPackCard>& Out)
{
	Out.Reset();
	if (Heroes.Num() == 0)
	{
		return false;
	}
	bool bAll = true;
	// One Uncommon each, then the Rares to different heroes (a random few when the party is odd).
	const TArray<int32> Uncommons = DealOrder(Heroes.Num(), PackUncommons(Heroes.Num()), Rng);
	const TArray<int32> Rares = DealOrder(Heroes.Num(), PackRares(Heroes.Num()), Rng);
	for (int32 Pass = 0; Pass < 2; ++Pass)
	{
		for (const int32 HeroIndex : Pass == 0 ? Uncommons : Rares)
		{
			FSimPackCard Card;
			if (RollCard(Content, Heroes[HeroIndex], HeroIndex, Pass == 0 ? 1 : 2, ESimPullKind::Pack, Rng, Card))
			{
				Out.Add(Card);
			}
			else
			{
				bAll = false;
			}
		}
	}
	return bAll && Out.Num() > 0;
}

bool SimBooster::OpenChest(const FSimContent& Content, const FSimPackHero& Hero, FSimRng& Rng, TArray<FSimPackCard>& Out)
{
	Out.Reset();
	TArray<FName> Taken;
	for (int32 Index = 0; Index < ChestChoices; ++Index)
	{
		FSimPackCard Card;
		const int32 Tier = ChestTier(Rng.RollPercent(), Hero.Bonus());
		if (!RollCard(Content, Hero, 0, Tier, ESimPullKind::Chest, Rng, Card, &Taken))
		{
			return false;
		}
		Taken.Add(Card.BaseId);
		Out.Add(Card);
	}
	return true;
}

bool SimBooster::RollLegendary(const FSimContent& Content, const FSimPackHero& Hero, int32 HeroIndex, FSimRng& Rng, FSimPackCard& Out)
{
	return RollCard(Content, Hero, HeroIndex, 3, ESimPullKind::Singleton, Rng, Out);
}

bool SimBooster::CampaignReward(const FSimContent& Content, const TArray<FSimPackHero>& Heroes, FSimRng& Rng,
	TArray<FSimPackCard>& OutLegendaryChoices, TArray<FSimPackCard>& OutRares)
{
	OutLegendaryChoices.Reset();
	OutRares.Reset();
	if (Heroes.Num() == 0)
	{
		return false;
	}
	bool bAll = true;
	TArray<FName> Taken; // no two choices of the same card
	for (const int32 HeroIndex : DealOrder(Heroes.Num(), RewardLegendaryChoices, Rng))
	{
		FSimPackCard Card;
		if (RollCard(Content, Heroes[HeroIndex], HeroIndex, 3, ESimPullKind::Reward, Rng, Card, &Taken))
		{
			Taken.Add(Card.BaseId);
			OutLegendaryChoices.Add(Card);
		}
		else
		{
			bAll = false;
		}
	}
	for (const int32 HeroIndex : DealOrder(Heroes.Num(), RewardRares, Rng))
	{
		FSimPackCard Card;
		if (RollCard(Content, Heroes[HeroIndex], HeroIndex, 2, ESimPullKind::Reward, Rng, Card))
		{
			OutRares.Add(Card);
		}
		else
		{
			bAll = false;
		}
	}
	return bAll;
}

const TCHAR* SimBooster::KindName(ESimPullKind Kind)
{
	switch (Kind)
	{
	case ESimPullKind::Chest: return TEXT("chest");
	case ESimPullKind::Singleton: return TEXT("Legendary drop");
	case ESimPullKind::Reward: return TEXT("campaign reward");
	default: return TEXT("pack");
	}
}
