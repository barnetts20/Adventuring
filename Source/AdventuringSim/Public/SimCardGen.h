// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimCardDefs.h"

struct FSimContent;
struct FSimRng;

/**
 * Procedural card tiers (design doc, Deck system: stacked rarity; Sam, 2026-11-29). A card above Common with no
 * hand-written version at that tier is a generated instance: its own card id, "base~tier.quality.seed"
 * (sunder~2.14.3071), which names everything needed to rebuild it. FSimContent::FindCard builds an instance's card
 * the first time it is asked for and keeps it, so decks, hands and save games hold instance ids like any other id.
 *
 * Rarity stacks. Each tier keeps every line below it and adds one rules line of its own, so a generated Legendary
 * shows four: the Common's text, the Uncommon line, the Rare line and the Legendary line (FSimCardDef::TierLines).
 * Gating a card down (SimFormulas::MaxCardTier: Uncommon at level 2, Rare at 5, Legendary at 11) only drops the
 * top lines; the lines it keeps are identical.
 *
 *   Uncommon   Numbers. Cards with a range: 0.8 to 1.3 of a step plus 0 to 1.5 flat, by quality (missiles: +1
 *              missile). Pushes, pulls and pure moves go TierMetres further (about 1.2 to 2.6 m). Cards with no
 *              range: +1 turn on their statuses, +1 resource gained; top quality makes it +2 (hard control stays +1;
 *              a draw goes +1 card).
 *   Rare       One structural modifier from the Rare pool (18 entries: on-hit statuses, damage over time, +to hit,
 *              wider areas, a bolt that arcs into a chain, range, cost, moves that don't provoke...), picked by the seed
 *              from the ones that fit the card. About 3 in 10 roll its stronger value (Keen +3 to hit instead of +2).
 *   Legendary  One transformative modifier from the smaller Legendary pool (9 entries: a strike that sweeps every
 *              adjacent enemy, a blast that grows and scars the ground, a second strike, free to cast...), picked by
 *              the seed from the ones that fit, with its own flavor text. Same 3-in-10 stronger roll.
 *
 * Quality (a percentile roll + QualityPerLuck per point of Luck, rolled with the drop) is the Uncommon line's variance; the seed is the Rare and Legendary
 * lines' choice and variance. The variance inside a tier is smaller than the step between tiers.
 * A tier built on a hand-written lower tier (a Legendary Thunderous Roar) adds only the lines above it.
 */
namespace SimCardGen
{
	/** Quality is a percentile roll plus QualityPerLuck per point of Luck: QualityStep is the middle, QualityTop the top 15%. */
	inline constexpr int32 QualityStep = 51;
	inline constexpr int32 QualityTop = 86;
	inline constexpr int32 QualityPerLuck = 5;
	/** Seeds run 0 to MaxSeed. */
	inline constexpr int32 MaxSeed = 9999;
	/** A seed's strength (0 to 1) at or above this gives whole-number Rare and Legendary values their stronger value (3 in 10). */
	inline constexpr double StrongFraction = 0.7;
	/** The Uncommon line adds one step times this, from lowest to highest quality... */
	inline constexpr double UncommonStepLow = 0.8;
	inline constexpr double UncommonStepHigh = 1.3;
	/** ...plus a flat part from 0 up to this. */
	inline constexpr double UncommonFlatHigh = 1.5;
	/** The step of a card that had no range of its own (a weapon attack's Uncommon line). */
	inline const FSimRange DefaultStep(1.0, 6.0);

	/** Quality as a fraction: 0 at the lowest roll, 1 at 100, past 1 with Luck (capped at 1.5). */
	ADVENTURINGSIM_API double QualityFraction(int32 Quality);
	/** Steps the Uncommon line adds to a ranged card, a real number (0 below Uncommon). */
	ADVENTURINGSIM_API double TierStepScale(int32 Tier, int32 Quality);
	/** Flat amount the Uncommon line adds to a ranged card (0 below Uncommon). */
	ADVENTURINGSIM_API double TierFlat(int32 Tier, int32 Quality);
	/** Turns or resource the Uncommon line adds to a card with no ranges (distances use TierMetres). */
	ADVENTURINGSIM_API int32 TierNonDiceSteps(int32 Tier, int32 Quality);
	/**
	 * The Uncommon line's distance lever, in metres (gridless, Sam 2026-12-01): pushes, pulls and moves go this much
	 * further. 1.5 m x (0.8 + 0.9 x quality fraction), to a tenth: about 1.2 m at the bottom, 2.6 m at 100, more with Luck.
	 */
	ADVENTURINGSIM_API double TierMetres(int32 Tier, int32 Quality);
	/** A metre amount between Weak and Strong by the seed's Strength (0..1), to a tenth: the Rare and Legendary distance lever. */
	ADVENTURINGSIM_API double StrengthMetres(double Weak, double Strong, double Strength);

	ADVENTURINGSIM_API FName InstanceId(FName BaseId, int32 Tier, int32 Quality, int32 Seed);
	/** True for an instance id, with its parts. */
	ADVENTURINGSIM_API bool ParseInstanceId(FName Id, FName& OutBaseId, int32& OutTier, int32& OutQuality, int32& OutSeed);

	/**
	 * The card id for BaseId (a Common) at Tier: the Common itself at 0, the hand-written card at that tier if
	 * there is one, else an instance. NAME_None if BaseId isn't a card.
	 */
	ADVENTURINGSIM_API FName CardForTier(const FSimContent& Content, FName BaseId, int32 Tier, int32 Quality, int32 Seed);

	/** Builds an instance's card from its parts. False if BaseId isn't a card or Tier isn't 1-3. */
	ADVENTURINGSIM_API bool Generate(const FSimContent& Content, FName BaseId, int32 Tier, int32 Quality, int32 Seed, FSimCardDef& Out);
	/**
	 * A Legendary of BaseId by its name ("Meteor"): the first seed (1 up) whose Legendary it is, generated into Out.
	 * Returns that seed, or INDEX_NONE when no seed up to 256 gives it.
	 */
	ADVENTURINGSIM_API int32 GenerateLegendary(const FSimContent& Content, FName BaseId, const FString& Name, int32 Quality, FSimCardDef& Out);

	/** Names of the Rare and Legendary modifiers a generated card got (empty when it has none), for reports. */
	ADVENTURINGSIM_API void ModifierNames(const FSimContent& Content, FName CardId, FString& OutRare, FString& OutLegendary);
	/** Every Rare and Legendary modifier name, in pool order. */
	ADVENTURINGSIM_API void AllModifierNames(TArray<FString>& OutRare, TArray<FString>& OutLegendary);

	/** One drop's rolls. */
	struct ADVENTURINGSIM_API FSimCardDrop
	{
		int32 Tier = 0;
		int32 Quality = 0;
		int32 Seed = 0;
	};
	/** A quality roll: percentile + QualityPerLuck x Luck, at least 1. */
	ADVENTURINGSIM_API int32 RollQuality(FSimRng& Rng, int32 LuckModifier);
	/** Rolls a drop: tier (SimFormulas::DeckRollTier), quality (RollQuality), a seed. Tier is not gated here. */
	ADVENTURINGSIM_API FSimCardDrop RollDrop(FSimRng& Rng, int32 LuckModifier);
	/** Quality (RollQuality) and a seed, for a drop whose tier is already chosen (booster packs). */
	ADVENTURINGSIM_API FSimCardDrop RollDropAtTier(FSimRng& Rng, int32 Tier, int32 LuckModifier);
}
