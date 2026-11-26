// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimTypes.h"

/**
 * Every number formula from the design doc, in one place so tuning passes
 * only touch this file (and SimData). Each function names the doc section it
 * comes from.
 */
namespace SimFormulas
{
	inline constexpr int32 MinLevel = 1;
	inline constexpr int32 MaxLevel = 20;
	inline constexpr int32 BaseEvasion = 10;
	/** Bosses act twice a round: a second turn at this much lower initiative (design doc, Enemies). */
	inline constexpr int32 BossSecondTurnInitiativeOffset = 10;
	inline constexpr int32 BaseCritRange = 20;
	inline constexpr int32 PointBuyBudget = 27;
	inline constexpr int32 PointBuyMinScore = 8;
	inline constexpr int32 PointBuyMaxScore = 15;

	/** Half cover (a low wall next to the target, between it and a ranged attacker): + Evasion. */
	inline constexpr int32 HalfCoverEvasionBonus = 2;
	/** Ranged attack made while an enemy is adjacent to the attacker: - accuracy. Open question in the doc. */
	inline constexpr int32 RangedWhileEngagedPenalty = 2;
	/** Natural rolls that always miss / always hit. */
	inline constexpr int32 AutoMissRoll = 1;
	/** Marked: attacks against anyone but the marker take this accuracy penalty. Open question in the Warrior section. */
	inline constexpr int32 MarkedAccuracyPenalty = 2;
	/** Hidden: the attack that breaks stealth gets this accuracy bonus. */
	inline constexpr int32 HiddenAttackBonus = 2;
	/** Dodge (Rogue basic reaction): + Evasion against one attack. */
	inline constexpr int32 DodgeEvasionBonus = 2;
	/** Poisoned without a magnitude: damage per turn. */
	inline constexpr int32 DefaultPoisonDamage = 2;

	/** Attributes: modifier = (score - 10) / 2, rounded down. 8 -> -1, 9 -> -1, 10 -> 0, 17 -> +3. */
	ADVENTURINGSIM_API int32 AttributeModifier(int32 Score);

	/** Scaling by level / Accuracy: +2 at L1 rising to +6 at L17-20 (steps at 5, 9, 13, 17). */
	ADVENTURINGSIM_API int32 ProficiencyBonus(int32 Level);

	/** Point buy: cost of one score (8:0 ... 14:7, 15:9). Returns -1 outside 8..15. */
	ADVENTURINGSIM_API int32 PointBuyCost(int32 Score);

	/** Hero HP: class base + 3 x Might modifier at L1, then growth + Might modifier per level. Never below 1. */
	ADVENTURINGSIM_API int32 HeroMaxHP(int32 ClassBaseHP, int32 ClassGrowth, int32 MightModifier, int32 Level);

	/** Enemy tiers: HP by tier and level, interpolated between the doc's L1 / L10 / L20 anchors. Minions are always 1. */
	ADVENTURINGSIM_API int32 TierMaxHP(ESimTier Tier, int32 Level);

	/** Armor and Evasion: Evasion = 10 + Agility modifier + armor adjustment (+ shield or other bonuses). */
	ADVENTURINGSIM_API int32 Evasion(int32 AgilityModifier, int32 ArmorEvasionAdjust, int32 OtherBonus = 0);

	/** Accuracy: proficiency + governing attribute modifier + gear. */
	ADVENTURINGSIM_API int32 Accuracy(int32 Level, int32 GoverningModifier, int32 GearBonus = 0);

	/** Tempo (Agility meta bonus): speed in tiles = base + Agility modifier / 2 - armor penalty, at least 1. */
	ADVENTURINGSIM_API int32 Speed(int32 BaseSpeed, int32 AgilityModifier, int32 ArmorMovePenalty);

	/** Tempo: initiative bonus = Agility modifier - armor penalty. Initiative itself is d20 + this. */
	ADVENTURINGSIM_API int32 InitiativeBonus(int32 AgilityModifier, int32 ArmorInitiativePenalty);

	/** Fortune (Luck meta bonus): lowest natural roll that crits. 20 by default, 19 at Luck +2, 18 at Luck +4. */
	ADVENTURINGSIM_API int32 CritRangeMin(int32 LuckModifier);

	/** Brace (basic quick action): Guard gained. */
	ADVENTURINGSIM_API int32 BraceGuard(int32 Proficiency);

	/** Hit and damage: damage after Armor (reduced by Piercing), at least 1 on a hit. */
	ADVENTURINGSIM_API int32 MitigatedDamage(int32 RawDamage, int32 Armor, int32 Piercing);

	/** Default speed by size when a race or template doesn't set one. */
	ADVENTURINGSIM_API int32 DefaultSpeedForSize(ESimSize Size);
}
