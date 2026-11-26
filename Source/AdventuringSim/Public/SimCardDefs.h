// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimDice.h"
#include "SimTypes.h"

/**
 * Card content (design doc, Card schema): a frame plus a list of effect
 * primitives, each optionally wrapped in a condition. Loaded from
 * SimData/cards.json. Read-only during a fight.
 */

/** The Condition wrapper. */
struct ADVENTURINGSIM_API FSimCardCondition
{
	ESimConditionType Type = ESimConditionType::Always;
	/** NaturalAtLeast: the roll needed. */
	int32 Value = 0;
	/** TargetHasStatus / TargetLacksStatus. */
	ESimStatus Status = ESimStatus::Count;
};

/** One primitive. Fields a type doesn't use are ignored. */
struct ADVENTURINGSIM_API FSimCardEffect
{
	ESimEffectType Type = ESimEffectType::Attack;
	ESimEffectWho Who = ESimEffectWho::Target;
	/** Area size for the *Near* and Arc groups. */
	int32 Radius = 1;
	FSimCardCondition Condition;

	// ---- Attack / Damage / Heal / Guard ----
	/** Attack: multiples of the weapon's dice, written [W] in the doc. 0 = no weapon dice. */
	int32 WeaponDice = 1;
	/** Extra dice and flat amount. Damage, Heal and Guard use only this (plus the modifier). */
	FSimDice Dice;
	/** Attack: added to the attack roll. */
	int32 Accuracy = 0;
	/** Attack / Damage: Armor ignored. */
	int32 Piercing = 0;
	/** Attack / Damage: add the player's damage bonus. Heal / Guard: add the governing modifier. */
	bool bAddModifier = true;
	/** Attack: halve the damage after rolling (Volley). */
	bool bHalfDamage = false;

	// ---- ApplyStatus / RemoveStatus ----
	ESimStatus Status = ESimStatus::Count;
	/** Turns of the affected unit the status lasts. */
	int32 Duration = 1;
	/** Poisoned: damage per turn. */
	int32 Magnitude = 0;

	// ---- Move / Push / Pull / CreateTerrain ----
	/** Move: max tiles. Push / Pull: tiles. */
	int32 Distance = 1;
	/** Move: ignore the path (over obstacles and units) and land on the target tile. */
	bool bJump = false;
	/** Move: leaving reach doesn't provoke opportunity attacks. */
	bool bNoProvoke = false;
	ESimTileType Terrain = ESimTileType::Difficult;

	// ---- Draw / GainResource ----
	int32 Amount = 1;
};

struct ADVENTURINGSIM_API FSimCardDef
{
	FName Id;
	FString Name;
	/** Rules text for logs and UI. */
	FString Text;
	/** Archetype pool: warrior, rogue, magus, cleric, monster or global. */
	FName Pool;
	ESimCardSlot Slot = ESimCardSlot::Primary;

	/** Resource paid when played. Empty with Cost 0 for free cards. */
	FName Resource;
	int32 Cost = 0;

	ESimCardTarget Target = ESimCardTarget::Enemy;
	ESimCardRange RangeKind = ESimCardRange::Weapon;
	/** Tiles, for Fixed range. */
	int32 Range = 1;

	/** Equipped gear must carry one of these tags (main or off hand), e.g. Heavy for Cleave, Shield for Shield Wall. */
	ESimWeaponTags RequiresWeapon = ESimWeaponTags::None;

	/** Reaction cards: which reaction rule the card triggers. Its Attack effect, if any, shapes the shot (Overwatch). */
	ESimReaction Reaction = ESimReaction::None;

	/** Keyword tags such as "Attack", "Melee", "Defense". The AI and deck tools read these. */
	TArray<FName> Tags;
	TArray<FSimCardEffect> Effects;

	bool HasEffect(ESimEffectType Type) const
	{
		return Effects.ContainsByPredicate([Type](const FSimCardEffect& Effect) { return Effect.Type == Type; });
	}
	/** Cards that roll attacks count as attacks for Taunted and Hidden. */
	bool IsAttack() const { return HasEffect(ESimEffectType::Attack); }
};
