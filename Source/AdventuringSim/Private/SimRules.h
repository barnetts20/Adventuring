// Adventuring - headless rules core.
// Internal: state-changing rule operations shared by the turn loop (SimCombat) and card resolution (SimCards).

#pragma once

#include "CoreMinimal.h"
#include "SimCombatTypes.h"
#include "SimDice.h"

struct FSimContent;
struct FSimState;
struct FSimUnit;

/** Changes on top of a unit's basic weapon attack. Defaults = Strike / Stab. */
struct FSimAttackMods
{
	/** Multiples of the weapon's dice ([W]). */
	int32 WeaponDice = 1;
	FSimDice ExtraDice;
	int32 Accuracy = 0;
	int32 Piercing = 0;
	bool bAddDamageBonus = true;
	bool bHalfDamage = false;
};

struct FSimAttackOutcome
{
	bool bRolled = false;
	bool bHit = false;
	bool bCrit = false;
	int32 Natural = 0;
	int32 HPLost = 0;
	bool bDowned = false;
};

namespace SimRules
{
	FSimEvent MakeEvent(const FSimState& State, ESimEventType Type, int32 SourceId = INDEX_NONE, int32 TargetId = INDEX_NONE);

	/**
	 * Opens a reaction window. Returns the chosen option index, or INDEX_NONE for "pass".
	 * If the command carries no answer for this window yet, sets State.bAwaitingDecision
	 * and State.OpenDecision and returns INDEX_NONE: every caller must then stop and
	 * return straight away (SimCombat::ApplyCommandEx rolls the command back).
	 */
	int32 AskReaction(FSimState& State, const FSimDecision& Decision);

	/** Ends the fight when a side has no one standing. Returns true if it is over. */
	bool CheckCombatOver(FSimState& State, TArray<FSimEvent>& OutEvents);

	/** Attack total bonus against Target, with engagement, Marked and Hidden applied. */
	int32 AttackAccuracy(const FSimState& State, const FSimContent& Content, const FSimUnit& Attacker, const FSimUnit& Target, const FSimAttackMods& Mods);

	/**
	 * Rolls one weapon attack and applies its damage. Breaks the attacker's Hidden.
	 * Reaction windows: Dodge before the roll; Parry, Protective Instinct and Intercept after a hit.
	 * Check State.bAwaitingDecision after calling.
	 */
	FSimAttackOutcome ResolveAttack(FSimState& State, const FSimContent& Content, int32 AttackerId, int32 TargetId,
		const FSimAttackMods& Mods, TArray<FSimEvent>& OutEvents);

	/**
	 * Applies damage that has already been rolled. Armor (less Piercing) applies unless bDirect, which also skips Guard.
	 * Returns the damage that landed (HP lost plus Guard absorbed). Grants the target's on-damaged resource (Fury).
	 */
	int32 DealDamage(FSimState& State, int32 SourceId, int32 TargetId, int32 Raw, int32 Piercing, bool bDirect, bool bCrit, TArray<FSimEvent>& OutEvents);

	void Heal(FSimState& State, int32 SourceId, int32 TargetId, int32 Amount, TArray<FSimEvent>& OutEvents);
	void GainGuard(FSimState& State, int32 UnitId, int32 Amount, TArray<FSimEvent>& OutEvents);

	/** Adds a status, or refreshes it (longer duration, new source) if already present. */
	void ApplyStatus(FSimState& State, int32 TargetId, ESimStatus Status, int32 Duration, int32 SourceId, int32 Magnitude, TArray<FSimEvent>& OutEvents);
	void RemoveStatus(FSimState& State, int32 TargetId, ESimStatus Status, TArray<FSimEvent>& OutEvents);
	/** End of the unit's turn: every status loses a turn; expired ones are removed. */
	void TickStatuses(FSimState& State, int32 UnitId, TArray<FSimEvent>& OutEvents);

	/** Shuffles the deck into a fresh draw pile and clears hand and discard. */
	void ResetDeck(FSimState& State, int32 UnitId);
	/** Draws Count cards, reshuffling the discard pile when the draw pile runs out. Full hand: the card is burned. */
	void DrawCards(FSimState& State, int32 UnitId, int32 Count, TArray<FSimEvent>& OutEvents);

	/** Adds Delta to the unit's resource, clamped to [0, max]. */
	void ChangeResource(FSimState& State, int32 UnitId, int32 Delta, TArray<FSimEvent>& OutEvents);

	/**
	 * Walks the unit along Path one step at a time. Leaving a melee enemy's reach offers it an
	 * opportunity attack when bProvoke; entering an enemy's range offers Overwatch.
	 * bSpendMovement takes the cost from the turn's movement. The path must already be
	 * validated. Stops early if the unit goes down. Check State.bAwaitingDecision after calling.
	 */
	void MoveAlongPath(FSimState& State, const FSimContent& Content, int32 MoverId, const TArray<FIntPoint>& Path,
		bool bSpendMovement, bool bProvoke, TArray<FSimEvent>& OutEvents);

	/** Places the unit on a tile without walking (jumps, pushes, pulls). Emits ForcedMove. */
	void PlaceUnit(FSimState& State, int32 SourceId, int32 UnitId, const FIntPoint& To, TArray<FSimEvent>& OutEvents);

	/** Temporarily changes Open tiles within Radius of Center. */
	void CreateTerrain(FSimState& State, int32 SourceId, const FIntPoint& Center, int32 Radius, ESimTileType Type, int32 Duration, TArray<FSimEvent>& OutEvents);
	/** Restores terrain whose time is up (start of round). */
	void ExpireTerrain(FSimState& State, TArray<FSimEvent>& OutEvents);
}
