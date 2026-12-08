// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimRange.h"
#include "SimFormulas.h"
#include "SimGeo.h"
#include "SimTypes.h"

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
	FSimRange Damage;
	int32 Accuracy = 0;
	int32 DamageBonus = 0;
	int32 Piercing = 0;
	/** Chance in percent that the hit roll crits. */
	int32 CritChance = 5;
	/** A crit multiplies the rolled damage (weapon, extra ranges, sneak and smite; not the flat damage bonus). */
	double CritMultiplier = SimFormulas::CritMultiplier;
	/** Reach in metres, edge to edge. */
	double Range = 1.5;
	bool bRanged = false;
	/** A thrown weapon from the ranged loadout (javelins): ranged, but it flies as a throw. */
	bool bThrown = false;
	/** Which loadout this is (never Primary). */
	ESimLoadout Loadout = ESimLoadout::Melee;

	bool IsValid() const { return Weapon != nullptr; }
};

struct ADVENTURINGSIM_API FSimAttackRoll
{
	/** The percentile roll, 1-100, higher is better. */
	int32 Roll = 0;
	/** The chance it needed, in percent (SimCombatMath::HitChancePercent). */
	int32 HitChance = 0;
	/** The attacker's accuracy rating it was made with. */
	int32 Accuracy = 0;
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
	/** The melee loadout's weapon: the main hand, unless that is itself a ranged weapon (a bow, a focus). */
	ADVENTURINGSIM_API const FSimWeaponDef* MeleeWeapon(const FSimContent& Content, const FSimUnit& Unit);
	/** The ranged loadout's weapon: the ranged slot, else a ranged main hand (archers, casters' foci). */
	ADVENTURINGSIM_API const FSimWeaponDef* RangedWeapon(const FSimContent& Content, const FSimUnit& Unit);
	/** The loadout the unit fights with by default: Melee or Ranged, never Primary. */
	ADVENTURINGSIM_API ESimLoadout PrimaryLoadout(const FSimContent& Content, const FSimUnit& Unit);
	/** Whether the unit has a weapon for this loadout (Primary: any). */
	ADVENTURINGSIM_API bool HasLoadout(const FSimContent& Content, const FSimUnit& Unit, ESimLoadout Loadout);
	/** Every weapon tag the unit carries, both loadouts (what weapon-bound cards check). */
	ADVENTURINGSIM_API ESimWeaponTags GearTags(const FSimContent& Content, const FSimUnit& Unit);

	/**
	 * The attack with one loadout (Primary: the unit's usual one). A loadout the unit has no weapon for falls back to
	 * the other. Versatile weapons use their two-handed dice when the off hand is empty. A thrown weapon in the ranged
	 * slot attacks at its throwRange.
	 */
	ADVENTURINGSIM_API FSimAttackProfile GetAttackProfile(const FSimContent& Content, const FSimUnit& Unit, ESimLoadout Loadout = ESimLoadout::Primary);

	/**
	 * A basic attack on Target from where the unit stands: the loadout asked for if it reaches, or (Primary) the usual
	 * loadout if it reaches, else the other one. False when none of them can.
	 */
	ADVENTURINGSIM_API bool BasicAttackLoadout(const FSimState& State, const FSimContent& Content, const FSimUnit& Unit,
		const FSimUnit& Target, ESimLoadout Wanted, ESimLoadout& OutLoadout);

	/**
	 * Two-weapon fighting (tuning pass 4): a Light melee main hand with a Light off-hand weapon adds one
	 * off-hand swing to the basic attack, rolling the off-hand weapon's damage plus the damage modifier (no path
	 * bonus). False otherwise.
	 */
	ADVENTURINGSIM_API bool GetOffHandDamage(const FSimContent& Content, const FSimUnit& Unit, FSimRange& OutDamage);

	/**
	 * The old hit chance in percent: SimFormulas::HitPercentBase + PercentPerPoint x (Accuracy - Evasion), clamped to
	 * Min..MaxHitPercent. Collision combat no longer rolls it: SimDelivery sets the aim error from it against
	 * SimFormulas::AimReferenceEvasion.
	 */
	ADVENTURINGSIM_API int32 HitChancePercent(int32 AccuracyTotal, int32 Evasion);

	/**
	 * A blow that connected (collision combat, Sam 2026-12-01: no hit roll): its percentile Roll (1-100) crits in the
	 * top CritChance percent. Roll 0 means an ability turned it aside (Forewarn's foresight): a miss. HitChance is 100;
	 * Evasion is kept for the record only.
	 */
	ADVENTURINGSIM_API FSimAttackRoll ResolveAttackRoll(int32 Roll, int32 AccuracyTotal, int32 Evasion, int32 CritChance);

	/** Weapon damage + bonuses. On a crit the rolled damage is multiplied by CritMultiplier (flat bonuses once). */
	ADVENTURINGSIM_API int32 RollDamage(const FSimAttackProfile& Profile, bool bCrit, FSimRng& Rng);

	/** Guard soaks first, then HP. Returns what happened. */
	ADVENTURINGSIM_API FSimDamageResult ApplyDamage(FSimUnit& Target, int32 Damage);

	/** Walls block sight; low walls and units do not. */
	ADVENTURINGSIM_API bool HasLineOfSight(const FSimGrid& Grid, const FSimPos& From, const FSimPos& To);

	/** Half cover: the line of fire crosses a low wall close to the target (SimGeo::CoverReach). Melee attacks ignore cover. */
	ADVENTURINGSIM_API bool HasCover(const FSimGrid& Grid, const FSimPos& From, const FSimPos& To);

	/** True if any living enemy of Unit is within melee reach of it. */
	ADVENTURINGSIM_API bool IsEngaged(const FSimState& State, const FSimUnit& Unit);

	/** Unit vector from one point toward another; zero when they're the same point. */
	ADVENTURINGSIM_API FSimPos StepToward(const FSimPos& From, const FSimPos& To);

	/** Rear arc half-angle: an attacker more than this many degrees off Target's facing is behind it. */
	inline constexpr double RearArcDegrees = 112.5;

	/**
	 * True when From is in Target's rear arc: more than RearArcDegrees off its facing, a 135-degree wedge behind it
	 * (the old three tiles behind and the lines past them). Always false for a unit with no facing.
	 */
	ADVENTURINGSIM_API bool IsBehind(const FSimUnit& Target, const FSimPos& From);

	/**
	 * Could Attacker make its basic attack against Target from Position right now
	 * (ignoring the action budget and Taunted)? Checks teams, life, range (edge to edge), line of
	 * sight, and that a Hidden target is only attackable from melee reach.
	 */
	ADVENTURINGSIM_API bool CanAttackFrom(const FSimState& State, const FSimAttackProfile& Profile, const FSimUnit& Attacker,
		const FSimPos& Position, const FSimUnit& Target);

	/**
	 * Guardian's zone: Attacker stands next to a living, unstunned enemy on the Protective Instinct path
	 * who isn't Target, or Target stands next to such a Guardian on its own side (the zone covers the
	 * Guardian's neighbours), so the attack takes SimFormulas::GuardianZonePenalty. Bosses ignore the zone
	 * (tuning pass 11: with it, Boss wins ran at 88 to 90%); taunts still hold them.
	 */
	ADVENTURINGSIM_API bool InGuardianZone(const FSimState& State, const FSimUnit& Attacker, const FSimUnit& Target);

	/**
	 * Cross-class setups that pay another class's path an extra die (design doc, Class fantasy and synergies):
	 * a Rooted or Stunned target gives the Assassin one more sneak die, a Marked or Slowed target gives the
	 * Marksman one more [W] on Steady Aim. True when Target is set up for Unit's path.
	 */
	ADVENTURINGSIM_API bool IsSetUpFor(const FSimUnit& Unit, const FSimUnit& Target);

	/** Cross-class combos: Target is Exposed by someone other than Attacker, and the attack is a weapon attack. */
	ADVENTURINGSIM_API bool IsExposedFor(const FSimUnit& Attacker, const FSimUnit& Target, bool bWeaponAttack);
	/** Cross-class combos: Target is Slowed, Rooted or Stunned by a unit on Attacker's team other than Attacker. */
	ADVENTURINGSIM_API bool IsHeldFor(const FSimState& State, const FSimUnit& Attacker, const FSimUnit& Target);
	/** Either combo setup: the target the front line wants to cash in on. */
	ADVENTURINGSIM_API bool IsComboTargetFor(const FSimState& State, const FSimUnit& Attacker, const FSimUnit& Target, bool bWeaponAttack);

	/**
	 * Damage of one kind against Target, before Armor: halved (rounded down) if Target resists the kind,
	 * half again (rounded down) if it is vulnerable, unchanged if both or neither.
	 */
	ADVENTURINGSIM_API int32 TypedDamage(const FSimUnit& Target, ESimDamageKind Kind, int32 Raw);
	/** TypedDamage as a multiplier, for AI estimates: 0.5, 1 or 1.5. */
	ADVENTURINGSIM_API double DamageKindScale(const FSimUnit& Target, ESimDamageKind Kind);

	/** The living unit that has Unit Taunted, or INDEX_NONE. */
	ADVENTURINGSIM_API int32 GetTauntSourceId(const FSimState& State, const FSimUnit& Unit);

	/** Blinded: the accuracy it loses (its magnitude, or SimFormulas::BlindedDefaultPenalty), 0 when not Blinded. */
	ADVENTURINGSIM_API int32 BlindedPenalty(const FSimUnit& Unit);

	/** Chance (0..1) that an attack with this accuracy hits the given Evasion, crits included. */
	ADVENTURINGSIM_API double HitChance(int32 Accuracy, int32 Evasion, int32 CritChance);

	/** Chance (0..1) of a crit. */
	ADVENTURINGSIM_API double CritChance(int32 CritChancePercent);

}
