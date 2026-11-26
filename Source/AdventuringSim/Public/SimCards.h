// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimCombatTypes.h"

struct FSimCardDef;
struct FSimCardEffect;
struct FSimContent;
struct FSimState;
struct FSimUnit;

/** One way to aim a card: a unit, or a tile for Tile cards. */
struct ADVENTURINGSIM_API FSimCardTargetOption
{
	int32 TargetId = INDEX_NONE;
	FIntPoint Tile = FIntPoint(-1, -1);
};

/**
 * Card rules: when a card can be played, what it can be aimed at, and what it
 * does. SimCombat calls these for PlayCard commands; the AI and (later) the UI
 * use the same checks, so nothing offers a play the rules would reject.
 *
 * Playing a card: pay its cost, use its slot, move it to the discard pile,
 * then resolve its effects in order. Each effect lands on a group of units
 * (ESimEffectWho) and can be wrapped in a condition, usually on the result of
 * an earlier Attack effect of the same card on the same target.
 */
namespace SimCards
{
	/**
	 * Reckless Impulse: a primary card the unit may play as a bonus action (on its first turn of the
	 * fight, or a card drawn since its last turn). Doesn't check whether the bonus slot is free.
	 */
	ADVENTURINGSIM_API bool CanPlayAsBonus(const FSimUnit& Actor, const FSimCardDef& Card);

	/** How far the card reaches for this unit, in tiles (weapon reach or range, melee reach, or the card's fixed range). */
	ADVENTURINGSIM_API int32 GetReach(const FSimContent& Content, const FSimUnit& Actor, const FSimCardDef& Card);

	/** Target-independent checks: in hand, not Silenced, slot free, cost affordable, gear requirement met. */
	ADVENTURINGSIM_API bool CanPlayNow(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor,
		const FSimCardDef& Card, FString& OutError);

	/** Target checks: type, team, range, sight, Hidden, Taunted, and movement destinations. */
	ADVENTURINGSIM_API bool ValidateTarget(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor,
		const FSimCardDef& Card, int32 TargetId, const FIntPoint& Tile, FString& OutError);

	/** Every legal target for the card right now (ignores CanPlayNow). Units in unit order, tiles row by row. */
	ADVENTURINGSIM_API void ListTargets(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor,
		const FSimCardDef& Card, TArray<FSimCardTargetOption>& OutOptions);

	/** Units an effect lands on for a given aim, in unit order. Living units only. */
	ADVENTURINGSIM_API void CollectAffected(const FSimState& State, const FSimUnit& Actor, const FSimCardDef& Card,
		const FSimCardEffect& Effect, int32 TargetId, const FIntPoint& Tile, TArray<int32>& OutUnitIds);

	/** Plays a card that already passed CanPlayNow and ValidateTarget. */
	ADVENTURINGSIM_API void Resolve(FSimState& State, const FSimContent& Content, int32 ActorId, const FSimCardDef& Card,
		int32 TargetId, const FIntPoint& Tile, TArray<FSimEvent>& OutEvents);

	/**
	 * Rough value of a play in "expected HP of damage" units, for the AI: damage
	 * dealt, Guard and healing that matter now, statuses by weight, mobility that
	 * enables an attack. Not a rule; tune freely.
	 */
	ADVENTURINGSIM_API double EstimateValue(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor,
		const FSimCardDef& Card, const FSimCardTargetOption& Option);

	/** Expected damage of the basic weapon attack (Strike / Stab) against Target, on the same scale. */
	ADVENTURINGSIM_API double EstimateBasicAttack(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor,
		const FSimUnit& Target);
}
