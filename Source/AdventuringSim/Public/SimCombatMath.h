// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimDice.h"

struct FSimContent;
struct FSimGrid;
struct FSimRng;
struct FSimState;
struct FSimUnit;
struct FSimWeaponDef;

/** Everything needed to make one weapon attack, resolved from the unit and its gear. */
struct ADVENTURINGSIM_API FSimAttackProfile
{
	const FSimWeaponDef* Weapon = nullptr;
	FSimDice Damage;
	int32 Accuracy = 0;
	int32 DamageBonus = 0;
	int32 Piercing = 0;
	int32 CritRangeMin = 20;
	int32 Range = 1;
	bool bRanged = false;

	bool IsValid() const { return Weapon != nullptr; }
};

struct ADVENTURINGSIM_API FSimAttackRoll
{
	int32 Natural = 0;
	int32 Total = 0;
	int32 Evasion = 0;
	bool bHit = false;
	bool bCrit = false;
};

struct ADVENTURINGSIM_API FSimDamageResult
{
	/** Damage after Armor. */
	int32 Dealt = 0;
	int32 AbsorbedByGuard = 0;
	int32 HPLost = 0;
	bool bDowned = false;
};

/**
 * Pure combat math. No state changes except ApplyDamage, so every rule here is
 * unit-testable with fixed rolls.
 */
namespace SimCombatMath
{
	/** The unit's main-hand attack. Versatile weapons use their two-handed dice when the off hand is empty. */
	ADVENTURINGSIM_API FSimAttackProfile GetAttackProfile(const FSimContent& Content, const FSimUnit& Unit);

	/**
	 * To hit: natural 1 always misses; a natural roll at or above the crit range
	 * always hits and crits; otherwise d20 + accuracy must meet or beat Evasion.
	 */
	ADVENTURINGSIM_API FSimAttackRoll ResolveAttackRoll(int32 Natural, int32 AccuracyTotal, int32 Evasion, int32 CritRangeMin);

	/** Weapon dice + bonuses. On a crit the dice are rolled twice and summed (flat bonuses once). */
	ADVENTURINGSIM_API int32 RollDamage(const FSimAttackProfile& Profile, bool bCrit, FSimRng& Rng);

	/** Guard soaks first, then HP. Returns what happened. */
	ADVENTURINGSIM_API FSimDamageResult ApplyDamage(FSimUnit& Target, int32 Damage);

	/** Walls block sight; low walls and units do not. Endpoints are ignored. */
	ADVENTURINGSIM_API bool HasLineOfSight(const FSimGrid& Grid, const FIntPoint& From, const FIntPoint& To);

	/** Half cover: a low wall on the line of fire, adjacent to the target. Melee attacks ignore cover. */
	ADVENTURINGSIM_API bool HasCover(const FSimGrid& Grid, const FIntPoint& From, const FIntPoint& To);

	/** True if any living enemy of Unit is adjacent to it. */
	ADVENTURINGSIM_API bool IsEngaged(const FSimState& State, const FSimUnit& Unit);

	/**
	 * Could Attacker make its basic attack against Target from Position right now
	 * (ignoring the action budget and Taunted)? Checks teams, life, range, line of
	 * sight, and that a Hidden target is only attackable from an adjacent tile.
	 */
	ADVENTURINGSIM_API bool CanAttackFrom(const FSimState& State, const FSimAttackProfile& Profile, const FSimUnit& Attacker,
		const FIntPoint& Position, const FSimUnit& Target);

	/** The living unit that has Unit Taunted, or INDEX_NONE. */
	ADVENTURINGSIM_API int32 GetTauntSourceId(const FSimState& State, const FSimUnit& Unit);

	/** Chance (0..1) that an attack with this total bonus hits the given Evasion, natural 1 and crit range included. */
	ADVENTURINGSIM_API double HitChance(int32 Accuracy, int32 Evasion, int32 CritRangeMin);

	/** Chance (0..1) of a natural roll in the crit range. */
	ADVENTURINGSIM_API double CritChance(int32 CritRangeMin);

	/** Tiles on the line between two points (Bresenham), excluding both endpoints. */
	ADVENTURINGSIM_API void TraceLine(const FIntPoint& From, const FIntPoint& To, TArray<FIntPoint>& OutTiles);
}
