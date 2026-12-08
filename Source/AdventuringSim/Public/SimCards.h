// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimCombatTypes.h"

struct FSimCardDef;
struct FSimCardEffect;
struct FSimContent;
struct FSimState;
struct FSimUnit;
struct FSimPendingEcho;

/** One way to aim a card: a unit, or a point for Tile (point-target) cards. */
struct ADVENTURINGSIM_API FSimCardTargetOption
{
	int32 TargetId = INDEX_NONE;
	FSimPos Tile = FSimPos::Unset();
	/** The card's picks (ESimCardPick): enemies per missile or arrow, or the ally. Point picks use Tile. */
	TArray<int32> Picks;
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

	/** A "Spell"-tagged card with an Attack or Damage effect that rolls dice: what Overchannel can empower. */
	ADVENTURINGSIM_API bool IsDamageSpell(const FSimCardDef& Card);

	/** Overchannel: the extra dice an empower of Empower would buy on this card right now (0 if none). Cost already paid or not. */
	ADVENTURINGSIM_API int32 OverchannelDice(const FSimState& State, const FSimUnit& Actor, const FSimCardDef& Card, int32 Empower, bool bCostPaid);

	/** How far the card reaches for this unit, in metres edge to edge (weapon reach or range, melee reach, or the card's fixed range). */
	ADVENTURINGSIM_API double GetReach(const FSimContent& Content, const FSimUnit& Actor, const FSimCardDef& Card);

	/**
	 * Which weapon loadout the card's weapon attacks use (Sam 2026-12-02): bow cards (needs Ranged, a Shot, a "Ranged"
	 * card) the ranged one; throws the ranged one when it holds a thrown weapon (javelins), else the melee one (a
	 * thrown dagger); swings and melee-reach cards the melee one; spells and the rest the unit's usual one.
	 */
	ADVENTURINGSIM_API ESimLoadout CardLoadout(const FSimContent& Content, const FSimUnit& Actor, const FSimCardDef& Card);

	/** Target-independent checks: in hand, not Silenced, slot free, cost affordable, gear requirement met. */
	ADVENTURINGSIM_API bool CanPlayNow(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor,
		const FSimCardDef& Card, FString& OutError);

	/**
	 * A class basic action (FSimUnit::BasicActions, a "pool": "basic" card): the same slot, cost and gear checks
	 * as a card, but it needn't be in hand, and Silenced only blocks it if it is a Spell. Doesn't check the target.
	 */
	ADVENTURINGSIM_API bool CanUseBasicAction(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor,
		const FSimCardDef& Card, FString& OutError);
	/** Uses a basic action that passed CanUseBasicAction and ValidateTarget: slot, cost, a BasicActionUsed event, then its effects. */
	ADVENTURINGSIM_API void ResolveBasicAction(FSimState& State, const FSimContent& Content, int32 ActorId, const FSimCardDef& Card,
		int32 TargetId, const FSimPos& Tile, TArray<FSimEvent>& OutEvents, int32 BonusDice = 0, int32 BonusFlat = 0);
	/** Target checks: type, team, range, sight, Hidden, Taunted, and movement destinations. */
	ADVENTURINGSIM_API bool ValidateTarget(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor,
		const FSimCardDef& Card, int32 TargetId, const FSimPos& Tile, FString& OutError);

	/**
	 * Every legal target for the card right now (ignores CanPlayNow). Units in unit order; aimed point-target cards offer
	 * each enemy and the midpoints of close pairs; moves and other point-target cards offer points half a metre apart
	 * (SimGeo::NavStep) row by row (positions are free: these are the candidate set the AI tries).
	 */
	ADVENTURINGSIM_API void ListTargets(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor,
		const FSimCardDef& Card, TArray<FSimCardTargetOption>& OutOptions);

	/** Units an effect lands on for a given aim, in unit order. Living units only. */
	ADVENTURINGSIM_API void CollectAffected(const FSimState& State, const FSimUnit& Actor, const FSimCardDef& Card,
		const FSimCardEffect& Effect, int32 TargetId, const FSimPos& Tile, TArray<int32>& OutUnitIds);

	/**
	 * Plays a card that already passed CanPlayNow and ValidateTarget. bFromHand false runs only the
	 * effects (no cost, slot, hand, discard or CardPlayed event): Taunting Throw, Answered Prayer.
	 * From hand, an Evoker's damage spell spends State.PendingEmpower as Overchannel dice. A heal or Guard
	 * given to someone else grants the actor's on-support resource (Faith) once.
	 */
	/**
	 * The card's picks (FSimCardDef::PickKind), from FSimCommand::TargetIds: for Enemies, up to MaxPicks living enemies
	 * in range (missing ones repeat the main target); for Ally, at most one living ally other than the actor. Cards
	 * without picks take none.
	 */
	ADVENTURINGSIM_API bool ValidatePicks(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor, const FSimCardDef& Card,
		int32 TargetId, const TArray<int32>& Picks, FString& OutError);
	/** How many picks the card takes: its missiles (Magic Missile) or its shots (Rapid Fire); 1 for Ally; 0 otherwise. */
	ADVENTURINGSIM_API int32 MaxPicks(const FSimUnit& Actor, const FSimCardDef& Card);

	ADVENTURINGSIM_API void Resolve(FSimState& State, const FSimContent& Content, int32 ActorId, const FSimCardDef& Card,
		int32 TargetId, const FSimPos& Tile, TArray<FSimEvent>& OutEvents, bool bFromHand = true, int32 BonusDice = 0, int32 BonusFlat = 0);

	/**
	 * Echo (Phase A): plays an echoing card again from the start of its player's turn, at Echo.Percent of its damage,
	 * healing and Guard, at the same target or point. It fizzles when the target unit is gone.
	 */
	ADVENTURINGSIM_API void ResolveEcho(FSimState& State, const FSimContent& Content, int32 ActorId, const FSimPendingEcho& Echo,
		TArray<FSimEvent>& OutEvents);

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

	/**
	 * True when Value is better than Best by more than rounding noise. UE builds with /fp:fast, so two options that
	 * are equal on paper (a card and a basic attack with the same expected damage) can differ in the last bits
	 * depending on how the compiler ordered the sums. Comparing through this keeps the first option on a tie, so every
	 * compiler (and the Linux harness) makes the same AI choice.
	 */
	inline bool ValueBeats(double Value, double Best) { return Value > Best + 1.e-6; }
}
