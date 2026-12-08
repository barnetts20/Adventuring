// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimCombatTypes.h"

struct FSimAttackProfile;
struct FSimCardDef;
struct FSimContent;
struct FSimRng;
struct FSimState;
struct FSimUnit;

/**
 * Collision combat (Sam, 2026-12-01): there is no hit roll. A shot is a line from the shooter, bent by an aim error
 * that comes from the shooter's accuracy, and it strikes the first unit it touches, friend or foe, or the wall that
 * stops it. A melee swing sweeps an arc into its target and strikes the first unit the blade meets. A blast strikes
 * everyone around it with a clear line from its centre. This file holds that geometry: the rules (SimRules,
 * SimCards) decide what a strike does.
 */

/** One drawn path: what the greybox shows and the Traced event records. */
struct ADVENTURINGSIM_API FSimTrace
{
	ESimTraceKind Kind = ESimTraceKind::Shot;
	FSimPos From;
	FSimPos To;
	/** The unit it struck first, or INDEX_NONE. */
	int32 UnitId = INDEX_NONE;
	/** Stopped by a wall or cover, not by a unit or its range. */
	bool bBlocked = false;
	/** Swing: reach from the attacker's centre. Burst: radius. */
	double Metres = 0.0;
	/** Swing: where the blade started and where it stopped, degrees. */
	double ArcFrom = 0.0;
	double ArcTo = 0.0;

	/** The Traced event for this path. */
	FSimEvent ToEvent(int32 Round, int32 SourceId, FName Name) const;
};

/**
 * Evasion's jink (Sam, 2026-12-01): as a blow comes in, its target slips its body a little, a random way, up to a
 * distance its Evasion sets. The attacker aimed at where the target stood; the trace meets the body where it went.
 * Only the one unit moves, and only for that trace: the unit's real position doesn't change.
 */
struct ADVENTURINGSIM_API FSimBodyShift
{
	int32 UnitId = INDEX_NONE;
	FSimPos To;

	/** Where unit Id's body is for the trace. */
	FSimPos Of(int32 Id, const FSimPos& Position) const { return Id == UnitId ? To : Position; }
	bool IsSet() const { return UnitId != INDEX_NONE; }
};

/** One blow an aimed card lands: a unit and the share of the card's damage it takes. */
struct ADVENTURINGSIM_API FSimStrike
{
	int32 UnitId = INDEX_NONE;
	int32 DamagePercent = 100;
};

/** What one cast of an aimed card did. */
struct ADVENTURINGSIM_API FSimCastResult
{
	TArray<FSimTrace> Traces;
	/** In the order they happened. A unit hit by three pellets is in here three times. */
	TArray<FSimStrike> Strikes;
	/** Where a lob came down or a blast went off; unset otherwise. */
	FSimPos Landed = FSimPos::Unset();
	/** The aim error the cast used, radians. */
	double ErrorRadians = 0.0;
};

/** Many sampled casts of an aimed card at one point: the odds the aim preview and the AI read. */
struct ADVENTURINGSIM_API FSimCastPreview
{
	int32 Casts = 0;
	/** The aim error, degrees (one standard deviation). */
	double ErrorDegrees = 0.0;
	/** Chance each unit is struck at least once by a cast. */
	TMap<int32, double> StruckChance;
	/** Expected share of the card's damage each unit takes per cast (strikes x their percent / 100). */
	TMap<int32, double> DamageShare;
	/** Chance each unit is the first one struck (where a Chain starts). */
	TMap<int32, double> FirstChance;
	/** Where each sampled shot ended or each blast went off, for the scatter view. */
	TArray<FSimPos> Ends;
};

/** What a melee swing met. */
struct ADVENTURINGSIM_API FSimSwingResult
{
	/** The unit the blade met first (usually the target; someone standing in the sweep otherwise). */
	int32 StruckId = INDEX_NONE;
	FSimTrace Trace;
};

namespace SimDelivery
{
	/**
	 * The accuracy a shooter aims with, before anything about the target: its attack accuracy, ExtraAccuracy (a card's),
	 * the ranged-while-engaged penalty, Emboldened and Hidden.
	 */
	ADVENTURINGSIM_API int32 AimAccuracy(const FSimState& State, const FSimContent& Content, const FSimUnit& Shooter, int32 ExtraAccuracy);

	/**
	 * The aim error for an accuracy: the standard deviation of the shot's angle, radians. Set so a straight shot at a
	 * medium target SimFormulas::AimReferenceDistance away lands HitChancePercent(Accuracy, AimReferenceEvasion) of the
	 * time. SpreadScale multiplies it (a card's spread); Dazzled doubles it.
	 */
	ADVENTURINGSIM_API double AimErrorRadians(int32 Accuracy, double SpreadScale = 1.0, bool bDazzled = false);

	/** A ranged weapon's spread (scales the aim error): longer weapons are steadier (SimFormulas::AimSteadyRangeFraction). */
	ADVENTURINGSIM_API double WeaponSpread(double WeaponRange);

	/** The shooter's own steadiness (scales the aim error): SimFormulas::SteadiedSpreadScale after Steady, until it moves. */
	ADVENTURINGSIM_API double ShooterSpread(const FSimUnit& Shooter);

	/**
	 * The aim-error scale of a basic attack or attack card from Profile: a ranged weapon's WeaponSpread, a throw
	 * (bThrown, without a ranged weapon) SimFormulas::ThrownSpread, a spell 1.
	 */
	ADVENTURINGSIM_API double AttackSpread(const FSimAttackProfile& Profile, bool bThrown);

	/** Chance a straight shot with that aim error meets a circle of Radius whose centre is Distance away, nothing in the way. */
	ADVENTURINGSIM_API double ShotChance(double ErrorRadians, double Distance, double Radius);

	/** The error function (Abramowitz and Stegun 7.1.26, good to 1.5e-7). */
	ADVENTURINGSIM_API double Erf(double X);

	/**
	 * A straight shot from Shooter toward Aim with a random aim error: flies Range x ShotOvershoot past the shooter's
	 * edge, strikes the first unit it meets (Pierce more after it), and stops at walls; cover in front of a unit stops it
	 * LowCoverBlockPercent of the time. OutStruck lists the units struck, in order.
	 */
	ADVENTURINGSIM_API FSimTrace Shoot(const FSimState& State, const FSimUnit& Shooter, const FSimPos& Aim, double Range,
		double ErrorRadians, FSimRng& Rng, TArray<int32>& OutStruck, int32 Pierce = 0, const FSimBodyShift& Shift = FSimBodyShift(),
		bool bIgnoreCover = false);

	/**
	 * A melee swing at Target with a weapon of this reach (edge to edge) and sweep (degrees; 0 = a thrust). The blade
	 * comes in from one side and strikes the first unit in the sweep within reach and sight. The swinger picks the side
	 * that meets Target first when there is one. Deterministic. The blade is aimed at where Target stands; with a Shift
	 * (Target's jink) it meets the body where it slipped to, and a body that slipped out of the sweep is missed.
	 */
	ADVENTURINGSIM_API FSimSwingResult Swing(const FSimState& State, const FSimUnit& Attacker, const FSimUnit& Target, double Reach, double ArcDegrees,
		const FSimBodyShift& Shift = FSimBodyShift());

	/**
	 * How far a unit can slip from a blow: SimFormulas::JinkMetresPerPoint for each point of Evasion above
	 * JinkFloorEvasion; half while Rooted, none while Stunned or Asleep.
	 */
	ADVENTURINGSIM_API double JinkMetres(const FSimUnit& Unit);

	/** A random jink for Unit (a random way, a uniform distance up to JinkMetres). Unset when it can't slip. */
	ADVENTURINGSIM_API FSimBodyShift DrawJink(const FSimUnit& Unit, FSimRng& Rng);

	/**
	 * The chance a basic swing at Target meets Target, averaged over a fixed spread of its possible jinks (for the AI
	 * and the hover readout; no dice). OutOwnSideStruck: the chance it meets one of the attacker's own side instead.
	 */
	ADVENTURINGSIM_API double SwingChance(const FSimState& State, const FSimUnit& Attacker, const FSimUnit& Target, double Reach,
		double ArcDegrees, double* OutOwnSideStruck = nullptr);

	/**
	 * The aim error a shot at Target effectively has once Target's jink is counted: the sideways slip, seen from
	 * Distance away, adds to the angle error (a jink up to J slips sideways with a spread of J / sqrt 6).
	 */
	ADVENTURINGSIM_API double ErrorWithJink(double ErrorRadians, double JinkMetres, double Distance);

	/**
	 * Fires an aimed card (FSimCardDef::Delivery) at Aim. AimedId: the unit it is cast at (an enemy-targeted card's
	 * target); INDEX_NONE takes the body nearest the aim point. Reads the state; draws from Rng.
	 */
	ADVENTURINGSIM_API void Cast(const FSimState& State, const FSimContent& Content, const FSimUnit& Caster, const FSimCardDef& Card,
		const FSimPos& Aim, FSimRng& Rng, FSimCastResult& OutResult, int32 AimedId = INDEX_NONE);

	/** Samples Casts casts of the card at Aim on a private stream (the fight's dice don't move) and sums up the odds. */
	ADVENTURINGSIM_API void Preview(const FSimState& State, const FSimContent& Content, const FSimUnit& Caster, const FSimCardDef& Card,
		const FSimPos& Aim, int32 Casts, FSimCastPreview& OutPreview, int32 AimedId = INDEX_NONE);

	/**
	 * The odds of a basic weapon attack on Target, for the hover readout: a melee swing is worked out once (it is
	 * deterministic but for Dazzled), a shot is sampled Casts times on a private stream. Damage shares are 1 a strike.
	 */
	ADVENTURINGSIM_API void PreviewAttack(const FSimState& State, const FSimContent& Content, const FSimUnit& Attacker, const FSimUnit& Target,
		int32 Casts, FSimCastPreview& OutPreview);
}
