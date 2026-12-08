// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"

struct FSimContent;
struct FSimRng;

/**
 * Card loot (Sam, 2026-11-29; reworked 2026-12-04). Plain data and rolls, no UObjects, so the harness and the deck
 * manager's pack review share them. Commons never drop: they are the baseline pool every deck already has.
 *
 * Booster pack: a fixed shape that scales with the party. One Uncommon per hero, and one Rare per two heroes
 * (rounded up), each Rare to a different hero. A party of 4 opens 4 Uncommons and 2 Rares (Sam's example); a
 * party of 6 opens 6 and 3, so every hero's share is the same whatever the party size. No Legendaries.
 *
 * Chest: a choice for one hero. ChestChoices Uncommons, each with ChestRarePercent (+5 a point of bonus) to be a
 * Rare instead; the player keeps one.
 *
 * Legendaries are never in packs or chests (Sam, 2026-12-04):
 *   Singleton loot   RollLegendary: one Legendary for one hero, from a boss, a vault, a quest reward.
 *   Campaign reward  CampaignReward: RewardLegendaryChoices Legendaries spread over the party, the player keeps
 *                    RewardLegendaryKeeps; plus a Rare pack of RewardRares Rares spread over the party.
 *
 * Which card: DeckBiasPercent of pulls come from the hero's own deck (so drops upgrade cards it plays), the rest
 * from the whole class pool of numbered Commons. Any pull can mutate into another slot of its role band
 * (SimFormulas::DropMutationPercent).
 *
 * Bonus = the hero's Luck modifier + its class mastery rank. It raises quality (where the card lands inside its
 * tier) and a chest's Rare chance; it never changes a pack's shape.
 *
 * Class mastery (Sam, 2026-12-05): campaigns finished with that class in the party (any subclass), kept between
 * runs. A campaign counts when it ends, won or lost; one the player abandons doesn't. Ranks at 1, 3 and 6
 * campaigns, each +1 bonus on that class's loot.
 */
namespace SimBooster
{
	inline constexpr int32 UncommonsPerHero = 1;
	/** One Rare for every this many heroes, rounded up. */
	inline constexpr int32 HeroesPerRare = 2;
	inline constexpr int32 DeckBiasPercent = 50;

	inline constexpr int32 ChestChoices = 3;
	inline constexpr int32 ChestRarePercent = 25;

	inline constexpr int32 RewardLegendaryChoices = 6;
	inline constexpr int32 RewardLegendaryKeeps = 2;
	inline constexpr int32 RewardRares = 6;

	/** Campaigns finished with a class for mastery ranks 1, 2 and 3. */
	inline constexpr int32 MasteryCampaigns[] = { 1, 3, 6 };
	inline constexpr int32 MaxMasteryRank = 3;

	ADVENTURINGSIM_API int32 MasteryRank(int32 Campaigns);
	/** Campaigns needed for the next rank, or 0 at the top rank. */
	ADVENTURINGSIM_API int32 CampaignsForNextRank(int32 Campaigns);

	/** A pack's shape for a party. */
	ADVENTURINGSIM_API int32 PackUncommons(int32 PartySize);
	ADVENTURINGSIM_API int32 PackRares(int32 PartySize);
	/** A chest card's tier from its percentile roll: Rare at the top ChestRarePercent (+5 a point of bonus). */
	ADVENTURINGSIM_API int32 ChestTier(int32 Roll, int32 Bonus);

	/** One hero loot is for. */
	struct ADVENTURINGSIM_API FSimPackHero
	{
		/** The hero preset, for labels (guardian_warrior). */
		FName Subclass;
		FName Class;
		int32 LuckModifier = 0;
		int32 MasteryRank = 0;
		/** Card ids in the hero's deck (instances are fine; their Commons are used). Empty = class pool only. */
		TArray<FName> Deck;

		int32 Bonus() const;
	};

	/** Where a pulled card came from. */
	enum class ESimPullKind : uint8
	{
		Pack,
		Chest,
		Singleton,
		Reward,
		Count,
	};

	/** One pulled card. */
	struct ADVENTURINGSIM_API FSimPackCard
	{
		/** The card to add to the collection: a hand-written tier or a generated instance. */
		FName CardId;
		/** Its Common. */
		FName BaseId;
		/** Index into the heroes the loot was rolled for. */
		int32 Hero = 0;
		int32 Tier = 1;
		int32 Quality = 0;
		int32 Seed = 0;
		/** The slot it mutated into, 0 if it didn't. */
		int32 MutatedSlot = 0;
		ESimPullKind Kind = ESimPullKind::Pack;
		/** Picked from the hero's own deck (DeckBiasPercent) rather than the whole pool. */
		bool bFromDeck = false;
	};

	/** Numbered Commons of a class pool (the cards drops are made of), sorted by id. */
	ADVENTURINGSIM_API void ClassPool(const FSimContent& Content, FName Class, TArray<FName>& OutBaseIds);

	/** Rolls one card of a tier (1-3) for a hero. Avoid: Commons not to pick (no repeats inside one choice). */
	ADVENTURINGSIM_API bool RollCard(const FSimContent& Content, const FSimPackHero& Hero, int32 HeroIndex, int32 Tier, ESimPullKind Kind,
		FSimRng& Rng, FSimPackCard& Out, const TArray<FName>* Avoid = nullptr);

	/** A booster pack: PackUncommons and PackRares for the party, Uncommons first. */
	ADVENTURINGSIM_API bool OpenPack(const FSimContent& Content, const TArray<FSimPackHero>& Heroes, FSimRng& Rng, TArray<FSimPackCard>& Out);

	/** A chest for one hero: ChestChoices cards to choose one from. */
	ADVENTURINGSIM_API bool OpenChest(const FSimContent& Content, const FSimPackHero& Hero, FSimRng& Rng, TArray<FSimPackCard>& Out);

	/** Singleton loot: one Legendary for one hero. */
	ADVENTURINGSIM_API bool RollLegendary(const FSimContent& Content, const FSimPackHero& Hero, int32 HeroIndex, FSimRng& Rng, FSimPackCard& Out);

	/**
	 * The end of a campaign: RewardLegendaryChoices Legendaries spread over the party (keep RewardLegendaryKeeps of
	 * them) and a Rare pack of RewardRares Rares spread over the party (all kept).
	 */
	ADVENTURINGSIM_API bool CampaignReward(const FSimContent& Content, const TArray<FSimPackHero>& Heroes, FSimRng& Rng,
		TArray<FSimPackCard>& OutLegendaryChoices, TArray<FSimPackCard>& OutRares);

	ADVENTURINGSIM_API const TCHAR* KindName(ESimPullKind Kind);
}
