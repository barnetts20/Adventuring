// Adventuring - headless rules core.

#include "SimDelivery.h"

#include "SimCardDefs.h"
#include "SimCards.h"
#include "SimCombatMath.h"
#include "SimContent.h"
#include "SimFormulas.h"
#include "SimGrid.h"
#include "SimRng.h"
#include "SimRules.h"
#include "SimState.h"
#include "SimUnit.h"

namespace
{
	constexpr double DeliveryPi = 3.14159265358979323846;
	constexpr double DeliveryDegrees = 180.0 / DeliveryPi;

	/** A standard normal draw (Box-Muller). */
	double DeliveryGauss(FSimRng& Rng)
	{
		const double U1 = 1.0 - Rng.NextUnit(); // (0, 1]
		const double U2 = Rng.NextUnit();
		return FMath::Sqrt(-2.0 * FMath::Loge(U1)) * FMath::Cos(2.0 * DeliveryPi * U2);
	}

	FSimPos DeliveryDir(double Radians)
	{
		return FSimPos(FMath::Cos(Radians), FMath::Sin(Radians));
	}

	/** Angle in (-180, 180]. */
	double DeliveryWrap(double Degrees)
	{
		while (Degrees > 180.0) { Degrees -= 360.0; }
		while (Degrees <= -180.0) { Degrees += 360.0; }
		return Degrees;
	}

	/** How far a line from From along Dir runs before a wall, rock or the map's edge stops it, up to Length. */
	double DeliveryClearLength(const FSimState& State, const FSimPos& From, const FSimPos& Dir, double Length)
	{
		auto Clear = [&State, &From, &Dir](double T)
		{
			const FSimPos Point = From + Dir * T;
			return State.Grid.IsInBounds(Point) && SimCombatMath::HasLineOfSight(State.Grid, From, Point);
		};
		if (Length <= 0.0 || Clear(Length))
		{
			return FMath::Max(0.0, Length);
		}
		double Lo = 0.0;
		double Hi = Length;
		for (int32 Step = 0; Step < 22; ++Step)
		{
			const double Mid = 0.5 * (Lo + Hi);
			if (Clear(Mid)) { Lo = Mid; } else { Hi = Mid; }
		}
		return Lo;
	}

	struct FDeliveryHit
	{
		int32 UnitId = INDEX_NONE;
		double T = 0.0;
	};

	/** Living units a line from From along Dir meets within Length, nearest first. Skips Skip and units the line starts inside when bSkipInside. */
	void DeliveryUnitsAlong(const FSimState& State, const FSimPos& From, const FSimPos& Dir, double Length,
		const TArray<int32>& Skip, bool bSkipInside, TArray<FDeliveryHit>& OutHits, const FSimBodyShift& Shift = FSimBodyShift())
	{
		OutHits.Reset();
		for (const FSimUnit& Unit : State.Units)
		{
			if (!Unit.IsAlive() || Skip.Contains(Unit.Id))
			{
				continue;
			}
			const FSimPos ToCentre = Shift.Of(Unit.Id, Unit.Position) - From;
			const double Along = ToCentre.Dot(Dir);
			const double Off2 = ToCentre.SizeSquared() - Along * Along;
			const double R2 = Unit.Radius * Unit.Radius;
			if (Off2 > R2)
			{
				continue;
			}
			const double Half = FMath::Sqrt(FMath::Max(0.0, R2 - Off2));
			const double Enter = Along - Half;
			const double Exit = Along + Half;
			if (Exit <= 0.0 || (bSkipInside && Enter <= 0.0) || Enter > Length)
			{
				continue;
			}
			FDeliveryHit Hit;
			Hit.UnitId = Unit.Id;
			Hit.T = FMath::Max(0.0, Enter);
			OutHits.Add(Hit);
		}
		OutHits.Sort([](const FDeliveryHit& A, const FDeliveryHit& B)
		{
			return FMath::Abs(A.T - B.T) > SimGeo::Epsilon ? A.T < B.T : A.UnitId < B.UnitId;
		});
	}

	/**
	 * One straight line: strikes the first units it meets (Pierce more after the first), stops at walls, and cover in
	 * front of a unit stops it LowCoverBlockPercent of the time. Strikes go to OutStrikes (when given) with the
	 * falloff over the distance flown past StartOffset.
	 */
	FSimTrace DeliveryLine(const FSimState& State, ESimTraceKind Kind, const FSimPos& From, const FSimPos& Dir, double Length,
		const TArray<int32>& Skip, bool bSkipInside, int32 Pierce, int32 BasePercent, double FalloffPerMetre, double StartOffset,
		FSimRng& Rng, TArray<FSimStrike>* OutStrikes, const FSimBodyShift& Shift = FSimBodyShift(), double PierceLoss = 0.0,
		bool bIgnoreCover = false, bool bThroughWalls = false)
	{
		FSimTrace Trace;
		Trace.Kind = Kind;
		Trace.From = From;
		// Rail Shot: walls don't stop it.
		const double WallT = bThroughWalls ? Length : DeliveryClearLength(State, From, Dir, Length);
		int32 Passed = 0;
		double EndT = WallT;
		// Stopped short by a wall; a shot that flies off the battlefield is not blocked, it is gone.
		bool bBlocked = WallT < Length - 1.0e-3 && State.Grid.IsInBounds(From + Dir * (WallT + 0.05));

		TArray<FDeliveryHit> Hits;
		DeliveryUnitsAlong(State, From, Dir, Length, Skip, bSkipInside, Hits, Shift);
		int32 Left = Pierce;
		for (const FDeliveryHit& Hit : Hits)
		{
			if (Hit.T > WallT)
			{
				break;
			}
			const FSimUnit* Unit = State.FindUnit(Hit.UnitId);
			if (!bIgnoreCover && SimCombatMath::HasCover(State.Grid, From, Shift.Of(Unit->Id, Unit->Position))
				&& Rng.RollPercent() <= SimFormulas::LowCoverBlockPercent)
			{
				EndT = FMath::Max(0.0, Hit.T - 0.3);
				bBlocked = true;
				break;
			}
			if (Trace.UnitId == INDEX_NONE)
			{
				Trace.UnitId = Hit.UnitId;
			}
			if (OutStrikes)
			{
				FSimStrike Strike;
				Strike.UnitId = Hit.UnitId;
				const double Flown = FMath::Max(0.0, Hit.T - StartOffset);
				// A negative falloff is a ramp (Sniper Shot): the shot hits harder the farther it flew.
				Strike.DamagePercent = FMath::Max(0, FMath::RoundToInt(BasePercent * FMath::Max(0.0, 1.0 - FalloffPerMetre * Flown / 100.0)
					* FMath::Max(0.0, 1.0 - PierceLoss * Passed / 100.0)));
				OutStrikes->Add(Strike);
			}
			++Passed;
			if (Left-- <= 0)
			{
				EndT = Hit.T;
				bBlocked = false;
				break;
			}
		}
		Trace.To = From + Dir * EndT;
		Trace.bBlocked = bBlocked;
		return Trace;
	}

	/** A blast at Centre: everyone within Radius with a clear line from it (half damage past half the radius), then the shrapnel. */
	/** Selective deliveries strike only the caster's enemies. */
	bool DeliveryMayStrike(const FSimCardDelivery& Delivery, const FSimUnit* Caster, const FSimUnit& Unit)
	{
		return !Delivery.bSelective || !Caster || (Unit.Team != Caster->Team && Unit.Team != ESimTeam::Neutral);
	}

	/** The caster and, for a selective delivery, its whole side: what a line passes through untouched. */
	TArray<int32> DeliverySkips(const FSimState& State, const FSimCardDelivery& Delivery, const FSimUnit& Caster)
	{
		TArray<int32> Skip = { Caster.Id };
		if (Delivery.bSelective)
		{
			for (const FSimUnit& Unit : State.Units)
			{
				if (Unit.Id != Caster.Id && !DeliveryMayStrike(Delivery, &Caster, Unit))
				{
					Skip.Add(Unit.Id);
				}
			}
		}
		return Skip;
	}

	/**
	 * A blast at Centre: every unit within Radius (Delivery.Burst unless given) with a clear line to it. Caster: for a
	 * selective blast, and skipped when bSkipCaster (a Nova).
	 */
	void DeliveryBurst(const FSimState& State, const FSimCardDelivery& Delivery, const FSimPos& Centre, FSimRng& Rng, FSimCastResult& Out,
		const FSimUnit* Caster = nullptr, bool bSkipCaster = false, double RadiusOverride = 0.0)
	{
		const double Radius = RadiusOverride > 0.0 ? RadiusOverride : Delivery.Burst;
		Out.Landed = Centre;
		FSimTrace Blast;
		Blast.Kind = ESimTraceKind::Burst;
		Blast.From = Centre;
		Blast.To = Centre;
		Blast.Metres = Radius;
		for (const FSimUnit& Unit : State.Units)
		{
			if (!Unit.IsAlive())
			{
				continue;
			}
			if ((bSkipCaster && Caster && Unit.Id == Caster->Id) || !DeliveryMayStrike(Delivery, Caster, Unit))
			{
				continue;
			}
			const double Gap = SimGeo::GapToPoint(Unit, Centre);
			if (!SimGeo::Within(Gap, Radius) || (Gap > 0.0 && !SimCombatMath::HasLineOfSight(State.Grid, Centre, Unit.Position)))
			{
				continue;
			}
			FSimStrike Strike;
			Strike.UnitId = Unit.Id;
			Strike.DamagePercent = Gap <= 0.5 * Radius + SimGeo::Epsilon ? 100 : SimFormulas::BurstEdgePercent;
			Out.Strikes.Add(Strike);
			if (Blast.UnitId == INDEX_NONE)
			{
				Blast.UnitId = Unit.Id;
			}
		}
		Out.Traces.Add(Blast);

		if (Delivery.Shrapnel <= 0)
		{
			return;
		}
		const double Reach = Delivery.ShrapnelRange > 0.0 ? Delivery.ShrapnelRange : 2.0 * Radius;
		const double Step = 2.0 * DeliveryPi / Delivery.Shrapnel;
		const double Turn = Rng.NextUnit() * Step;
		const TArray<int32> NoSkip = Caster ? DeliverySkips(State, Delivery, *Caster) : TArray<int32>();
		for (int32 Index = 0; Index < Delivery.Shrapnel; ++Index)
		{
			Out.Traces.Add(DeliveryLine(State, ESimTraceKind::Shrapnel, Centre, DeliveryDir(Turn + Index * Step), Reach, NoSkip, true, 0,
				SimFormulas::ShrapnelPercent, 0.0, 0.0, Rng, &Out.Strikes));
		}
	}

	/**
	 * A blade swept through an arc (a Sweep) or all the way round (a spin): every body in reach inside the arc, with a
	 * clear line, takes the blow at full weight. Each one jinks as the blade comes (Evasion), unless the wielder is
	 * Hidden, and is met where its body went. Adds the strikes and the jinks; returns the swing's trace.
	 */
	FSimTrace DeliveryBlade(const FSimState& State, const FSimCardDelivery& Delivery, const FSimUnit& Caster, double Reach,
		double CentreDegrees, double ArcDegrees, FSimRng& Rng, FSimCastResult& Out)
	{
		const double Width = FMath::Clamp(ArcDegrees, 1.0, 360.0);
		const FSimPos From = Caster.Position;
		FSimTrace Blade;
		Blade.Kind = ESimTraceKind::Swing;
		Blade.From = From;
		Blade.To = From + DeliveryDir(CentreDegrees / DeliveryDegrees) * (Reach + Caster.Radius);
		Blade.Metres = Reach + Caster.Radius;
		Blade.ArcFrom = CentreDegrees + 0.5 * Width;
		Blade.ArcTo = CentreDegrees - 0.5 * Width;
		const bool bHidden = Caster.HasStatus(ESimStatus::Hidden);
		for (const FSimUnit& Unit : State.Units)
		{
			if (!Unit.IsAlive() || Unit.Id == Caster.Id || !DeliveryMayStrike(Delivery, &Caster, Unit))
			{
				continue;
			}
			// Only bodies the blade could reach are worth a jink (and a draw from the stream).
			if (!SimGeo::Within(SimGeo::Gap(Caster, Unit), Reach + 2.0 * SimDelivery::JinkMetres(Unit)))
			{
				continue;
			}
			const FSimBodyShift Jink = bHidden ? FSimBodyShift() : SimDelivery::DrawJink(Unit, Rng);
			const FSimPos Body = Jink.Of(Unit.Id, Unit.Position);
			if (Jink.IsSet())
			{
				FSimTrace Slip;
				Slip.Kind = ESimTraceKind::Jink;
				Slip.From = Unit.Position;
				Slip.To = Body;
				Slip.Metres = SimGeo::Distance(Slip.From, Slip.To);
				Slip.UnitId = Unit.Id;
				Out.Traces.Add(Slip);
			}
			const FSimPos ToUnit = Body - From;
			const double Distance = FMath::Max(ToUnit.Size(), SimGeo::Epsilon);
			if (!SimGeo::Within(Distance - Caster.Radius - Unit.Radius, Reach))
			{
				continue;
			}
			if (Width < 360.0)
			{
				// Inside the arc: the angle to its centre, widened by the half-angle its body covers.
				double Off = SimGeo::AngleOf(ToUnit) - CentreDegrees;
				while (Off > 180.0) { Off -= 360.0; }
				while (Off < -180.0) { Off += 360.0; }
				const double Covers = FMath::Asin(FMath::Min(1.0, Unit.Radius / Distance)) * DeliveryDegrees;
				if (FMath::Abs(Off) > 0.5 * Width + Covers)
				{
					continue;
				}
			}
			if (!SimCombatMath::HasLineOfSight(State.Grid, From, Body))
			{
				continue;
			}
			FSimStrike Struck;
			Struck.UnitId = Unit.Id;
			Out.Strikes.Add(Struck);
			Blade.UnitId = Blade.UnitId == INDEX_NONE ? Unit.Id : Blade.UnitId;
		}
		return Blade;
	}

	int32 DeliveryCardAccuracy(const FSimCardDef& Card)
	{
		for (const FSimCardEffect& Effect : Card.Effects)
		{
			if (Effect.Type == ESimEffectType::Attack || Effect.Type == ESimEffectType::Chain)
			{
				return Effect.Accuracy;
			}
		}
		return 0;
	}

	double DeliveryErfInv(double P)
	{
		double Lo = 0.0;
		double Hi = 6.0;
		for (int32 Step = 0; Step < 60; ++Step)
		{
			const double Mid = 0.5 * (Lo + Hi);
			if (SimDelivery::Erf(Mid) < P) { Lo = Mid; } else { Hi = Mid; }
		}
		return 0.5 * (Lo + Hi);
	}
}

FSimEvent FSimTrace::ToEvent(int32 Round, int32 SourceId, FName Name) const
{
	FSimEvent Event;
	Event.Type = ESimEventType::Traced;
	Event.Round = Round;
	Event.SourceId = SourceId;
	Event.TargetId = UnitId;
	Event.From = From;
	Event.To = To;
	Event.Metres = Metres;
	Event.Trace = Kind;
	Event.ArcFrom = ArcFrom;
	Event.ArcTo = ArcTo;
	Event.bCover = bBlocked;
	Event.bHit = UnitId != INDEX_NONE;
	Event.Name = Name;
	return Event;
}

namespace SimDelivery
{
	double Erf(double X)
	{
		const double Sign = X < 0.0 ? -1.0 : 1.0;
		const double A = FMath::Abs(X);
		const double T = 1.0 / (1.0 + 0.3275911 * A);
		const double Poly = ((((1.061405429 * T - 1.453152027) * T + 1.421413741) * T - 0.284496736) * T + 0.254829592) * T;
		return Sign * (1.0 - Poly * FMath::Exp(-A * A));
	}

	int32 AimAccuracy(const FSimState& State, const FSimContent& Content, const FSimUnit& Shooter, int32 ExtraAccuracy)
	{
		const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Shooter);
		int32 Accuracy = Profile.Accuracy + ExtraAccuracy;
		if (SimCombatMath::IsEngaged(State, Shooter))
		{
			Accuracy -= SimFormulas::RangedWhileEngagedPenalty;
		}
		if (Shooter.HasStatus(ESimStatus::Emboldened))
		{
			Accuracy += SimFormulas::EmboldenedAccuracyBonus;
		}
		if (Shooter.HasStatus(ESimStatus::Hidden))
		{
			Accuracy += SimFormulas::HiddenAttackBonus;
		}
		Accuracy -= SimCombatMath::BlindedPenalty(Shooter);
		return Accuracy;
	}

	double AimErrorRadians(int32 Accuracy, double SpreadScale, bool bDazzled)
	{
		const double Chance = SimCombatMath::HitChancePercent(Accuracy, SimFormulas::AimReferenceEvasion) / 100.0;
		const double HalfAngle = FMath::Atan(SimFormulas::AimReferenceRadius / SimFormulas::AimReferenceDistance);
		double Error = HalfAngle / (FMath::Sqrt(2.0) * DeliveryErfInv(Chance));
		Error *= FMath::Max(0.0, SpreadScale);
		if (bDazzled)
		{
			Error *= SimFormulas::DazzledSpreadScale;
		}
		return FMath::Max(Error, 1.0e-4);
	}

	double WeaponSpread(double WeaponRange)
	{
		const double Steady = WeaponRange * SimFormulas::AimSteadyRangeFraction;
		return SimFormulas::AimReferenceDistance / FMath::Max(SimFormulas::AimReferenceDistance, Steady);
	}

	double ShooterSpread(const FSimUnit& Shooter)
	{
		return Shooter.Budget.bSteadied && !Shooter.Budget.bMovedThisTurn ? SimFormulas::SteadiedSpreadScale : 1.0;
	}

	double AttackSpread(const FSimAttackProfile& Profile, bool bThrown)
	{
		if (Profile.bRanged && !Profile.bThrown)
		{
			return WeaponSpread(Profile.Range);
		}
		return (bThrown || Profile.bThrown) ? SimFormulas::ThrownSpread : 1.0;
	}

	double JinkMetres(const FSimUnit& Unit)
	{
		if (!Unit.IsAlive() || Unit.HasStatus(ESimStatus::Stunned) || Unit.HasStatus(ESimStatus::Asleep))
		{
			return 0.0;
		}
		double Metres = SimFormulas::JinkMetresPerPoint * FMath::Max(0, Unit.GetEvasion() - SimFormulas::JinkFloorEvasion);
		if (Unit.HasStatus(ESimStatus::Rooted))
		{
			Metres *= 0.5;
		}
		return Metres;
	}

	FSimBodyShift DrawJink(const FSimUnit& Unit, FSimRng& Rng)
	{
		FSimBodyShift Shift;
		const double Metres = JinkMetres(Unit);
		if (Metres <= 0.0)
		{
			return Shift;
		}
		const double Angle = Rng.Uniform(0.0, 2.0 * DeliveryPi);
		const double Distance = Rng.Uniform(0.0, Metres);
		Shift.UnitId = Unit.Id;
		Shift.To = Unit.Position + DeliveryDir(Angle) * Distance;
		return Shift;
	}

	double SwingChance(const FSimState& State, const FSimUnit& Attacker, const FSimUnit& Target, double Reach, double ArcDegrees,
		double* OutOwnSideStruck)
	{
		// A fixed spread of jinks: 8 ways at 2 distances (the middles of the halves of the range), or standing still when
		// the target can't slip. The same answer every time for the same board.
		const double Metres = JinkMetres(Target);
		int32 Samples = 0;
		int32 OnTarget = 0;
		int32 OnOwn = 0;
		auto Count = [&](const FSimBodyShift& Shift)
		{
			const FSimSwingResult Result = Swing(State, Attacker, Target, Reach, ArcDegrees, Shift);
			++Samples;
			if (Result.StruckId == Target.Id)
			{
				++OnTarget;
			}
			else if (const FSimUnit* Struck = State.FindUnit(Result.StruckId))
			{
				OnOwn += Struck->Team == Attacker.Team ? 1 : 0;
			}
		};
		if (Metres <= 0.0)
		{
			Count(FSimBodyShift());
		}
		else
		{
			constexpr int32 Ways = 8;
			for (int32 Way = 0; Way < Ways; ++Way)
			{
				for (const double Fraction : { 0.25, 0.75 })
				{
					FSimBodyShift Shift;
					Shift.UnitId = Target.Id;
					Shift.To = Target.Position + DeliveryDir(2.0 * DeliveryPi * (Way + 0.5) / Ways) * (Metres * Fraction);
					Count(Shift);
				}
			}
		}
		if (OutOwnSideStruck)
		{
			*OutOwnSideStruck = double(OnOwn) / Samples;
		}
		return double(OnTarget) / Samples;
	}

	double ErrorWithJink(double ErrorRadians, double Jink, double Distance)
	{
		if (Jink <= 0.0)
		{
			return ErrorRadians;
		}
		const double Sideways = Jink / FMath::Sqrt(6.0) / FMath::Max(Distance, 0.5);
		return FMath::Sqrt(ErrorRadians * ErrorRadians + Sideways * Sideways);
	}

	double ShotChance(double ErrorRadians, double Distance, double Radius)
	{
		if (Distance <= Radius)
		{
			return 1.0;
		}
		const double HalfAngle = FMath::Asin(FMath::Clamp(Radius / Distance, 0.0, 1.0));
		return Erf(HalfAngle / (FMath::Sqrt(2.0) * FMath::Max(ErrorRadians, 1.0e-6)));
	}

	FSimTrace Shoot(const FSimState& State, const FSimUnit& Shooter, const FSimPos& Aim, double Range, double ErrorRadians, FSimRng& Rng,
		TArray<int32>& OutStruck, int32 Pierce, const FSimBodyShift& Shift, bool bIgnoreCover)
	{
		OutStruck.Reset();
		FSimPos Toward = Aim - Shooter.Position;
		if (Toward.IsZero())
		{
			Toward = Shooter.Facing.IsZero() ? FSimPos(1.0, 0.0) : Shooter.Facing;
		}
		const double Angle = FMath::Atan2(Toward.Y, Toward.X) + DeliveryGauss(Rng) * ErrorRadians;
		const TArray<int32> Skip = { Shooter.Id };
		TArray<FSimStrike> Strikes;
		const FSimTrace Trace = DeliveryLine(State, ESimTraceKind::Shot, Shooter.Position, DeliveryDir(Angle),
			(Range + Shooter.Radius) * SimFormulas::ShotOvershoot, Skip, false, Pierce, 100, 0.0, 0.0, Rng, &Strikes, Shift, 0.0, bIgnoreCover);
		for (const FSimStrike& Strike : Strikes)
		{
			OutStruck.Add(Strike.UnitId);
		}
		return Trace;
	}

	FSimSwingResult Swing(const FSimState& State, const FSimUnit& Attacker, const FSimUnit& Target, double Reach, double ArcDegrees,
		const FSimBodyShift& Shift)
	{
		// The blade is aimed at where Target stood; a jinked target is met (or missed) where its body went.
		const bool bJinked = Shift.UnitId == Target.Id;
		const int32 Fallback = bJinked ? INDEX_NONE : Target.Id;
		FSimSwingResult Result;
		const FSimPos From = Attacker.Position;
		const FSimPos ToTarget = Target.Position - From;
		const double TargetAngle = SimGeo::AngleOf(ToTarget.IsZero() ? FSimPos(1.0, 0.0) : ToTarget);

		// A thrust: a straight line into the target, striking the first body on it within reach.
		if (ArcDegrees <= 0.0)
		{
			const FSimPos Dir = ToTarget.IsZero() ? FSimPos(1.0, 0.0) : ToTarget.Normal();
			TArray<FDeliveryHit> Hits;
			const TArray<int32> Skip = { Attacker.Id };
			// The thrust drives through the spot it was aimed at, as far as the weapon reaches.
			DeliveryUnitsAlong(State, From, Dir, Attacker.Radius + Reach + Target.Radius, Skip, false, Hits, Shift);
			int32 Struck = Fallback;
			for (const FDeliveryHit& Hit : Hits)
			{
				const FSimUnit* Unit = State.FindUnit(Hit.UnitId);
				if (Unit && SimGeo::Within(SimGeo::Distance(From, Shift.Of(Unit->Id, Unit->Position)) - Attacker.Radius - Unit->Radius, Reach))
				{
					Struck = Hit.UnitId;
					break;
				}
			}
			const FSimUnit* StruckUnit = State.FindUnit(Struck);
			Result.StruckId = Struck;
			Result.Trace.Kind = ESimTraceKind::Thrust;
			Result.Trace.From = From;
			Result.Trace.To = StruckUnit ? Shift.Of(StruckUnit->Id, StruckUnit->Position) - Dir * StruckUnit->Radius
				: From + Dir * (Attacker.Radius + Reach);
			Result.Trace.UnitId = Struck;
			Result.Trace.Metres = Reach + Attacker.Radius;
			Result.Trace.ArcFrom = TargetAngle;
			Result.Trace.ArcTo = TargetAngle;
			return Result;
		}

		const double Half = 0.5 * ArcDegrees;
		// The blade comes in from Side (+1: from the larger angle, -1: the smaller) and sweeps down to the target.
		// The first unit it meets is the one whose near edge is furthest along the sweep.
		auto SweepFrom = [&](double Side, const FSimBodyShift& Bodies, double& OutContact) -> int32
		{
			int32 Best = INDEX_NONE;
			double BestContact = -1.0e9;
			for (const FSimUnit& Unit : State.Units)
			{
				const FSimPos UnitAt = Bodies.Of(Unit.Id, Unit.Position);
				if (!Unit.IsAlive() || Unit.Id == Attacker.Id
					|| !SimGeo::Within(SimGeo::Distance(From, UnitAt) - Attacker.Radius - Unit.Radius, Reach))
				{
					continue;
				}
				if (Unit.Id != Target.Id && !SimCombatMath::HasLineOfSight(State.Grid, From, UnitAt))
				{
					continue;
				}
				const FSimPos ToUnit = UnitAt - From;
				const double Distance = ToUnit.Size();
				const double Spread = Distance <= Unit.Radius ? 180.0 : FMath::Asin(FMath::Clamp(Unit.Radius / Distance, 0.0, 1.0)) * DeliveryDegrees;
				const double Offset = DeliveryWrap(SimGeo::AngleOf(ToUnit) - TargetAngle) * Side;
				// The sweep runs over offsets Half down to 0: the unit is in it when [Offset - Spread, Offset + Spread] meets [0, Half].
				if (Offset + Spread < 0.0 || Offset - Spread > Half)
				{
					continue;
				}
				const double Contact = FMath::Min(Half, Offset + Spread);
				const bool bBetter = Contact > BestContact + SimGeo::Epsilon
					|| (FMath::Abs(Contact - BestContact) <= SimGeo::Epsilon && (Unit.Id == Target.Id || (Best != Target.Id && Unit.Id < Best)));
				if (bBetter)
				{
					Best = Unit.Id;
					BestContact = Contact;
				}
			}
			OutContact = BestContact;
			return Best;
		};

		// The swinger commits to a side from where everyone stands (no peeking at the jink), then the blade sweeps it.
		const FSimBodyShift NoShift;
		double ContactRight = 0.0;
		double ContactLeft = 0.0;
		const int32 Right = SweepFrom(1.0, NoShift, ContactRight);
		const int32 Left = Right == Target.Id ? INDEX_NONE : SweepFrom(-1.0, NoShift, ContactLeft);
		const bool bLeft = Right != Target.Id && Left == Target.Id;
		const double Side = bLeft ? -1.0 : 1.0;
		int32 Struck = bLeft ? Left : Right;
		double Contact = bLeft ? ContactLeft : ContactRight;
		if (bJinked)
		{
			Struck = SweepFrom(Side, Shift, Contact);
		}
		if (Struck == INDEX_NONE)
		{
			// Nothing in the sweep: a clean miss when the target slipped out of it (otherwise the target, as before).
			Struck = Fallback;
			Contact = 0.0;
		}

		const FSimUnit* StruckUnit = State.FindUnit(Struck);
		Result.StruckId = Struck;
		Result.Trace.Kind = ESimTraceKind::Swing;
		Result.Trace.From = From;
		Result.Trace.UnitId = Struck;
		Result.Trace.Metres = Reach + Attacker.Radius;
		Result.Trace.ArcFrom = TargetAngle + Side * Half;
		Result.Trace.ArcTo = TargetAngle + Side * FMath::Clamp(Contact, 0.0, Half);
		if (StruckUnit)
		{
			const FSimPos StruckAt = Shift.Of(StruckUnit->Id, StruckUnit->Position);
			const FSimPos Dir = (StruckAt - From).Normal();
			Result.Trace.To = StruckAt - Dir * StruckUnit->Radius;
		}
		else
		{
			Result.Trace.To = Target.Position;
		}
		return Result;
	}

	void Cast(const FSimState& State, const FSimContent& Content, const FSimUnit& Caster, const FSimCardDef& Card, const FSimPos& Aim,
		FSimRng& Rng, FSimCastResult& OutResult, int32 AimedId)
	{
		OutResult = FSimCastResult();
		const FSimCardDelivery& Delivery = Card.Delivery;
		// A bow card that isn't a plain shot (Piercing Shot, Sniper Shot) keeps the bow's steadiness; spells aim on their own.
		const double WeaponSteadiness = Card.Tags.Contains(FName(TEXT("Spell"))) ? 1.0
			: AttackSpread(SimCombatMath::GetAttackProfile(Content, Caster, SimCards::CardLoadout(Content, Caster, Card)), false);
		const double Error = AimErrorRadians(AimAccuracy(State, Content, Caster, DeliveryCardAccuracy(Card)),
			Delivery.Spread * ShooterSpread(Caster) * WeaponSteadiness, Caster.HasStatus(ESimStatus::Dazzled));
		// Falloff less ramp, per metre (a negative value gains with distance).
		const double NetFalloff = Delivery.Falloff - Delivery.Ramp;
		OutResult.ErrorRadians = Error;
		const double Reach = SimCards::GetReach(Content, Caster, Card);
		const FSimPos From = Caster.Position;
		FSimPos Toward = Aim - From;
		if (Toward.IsZero())
		{
			Toward = Caster.Facing.IsZero() ? FSimPos(1.0, 0.0) : Caster.Facing;
		}
		const double AimDistance = Toward.Size();
		const double BaseAngle = FMath::Atan2(Toward.Y, Toward.X);
		const TArray<int32> SkipCaster = DeliverySkips(State, Delivery, Caster);

		// The unit it is cast at: the card's target, else the body the aim point is on or nearest (within
		// SimFormulas::AimedJinkReach).
		const FSimUnit* Aimed = AimedId != INDEX_NONE ? State.FindUnit(AimedId) : nullptr;
		if (!Aimed)
		{
			double AimedGap = SimFormulas::AimedJinkReach;
			for (const FSimUnit& Unit : State.Units)
			{
				const double Gap = Unit.IsAlive() && Unit.Id != Caster.Id ? FMath::Max(0.0, SimGeo::GapToPoint(Unit, Aim)) : AimedGap;
				if (Gap < AimedGap)
				{
					Aimed = &Unit;
					AimedGap = Gap;
				}
			}
		}
		Aimed = Aimed && Aimed->IsAlive() ? Aimed : nullptr;

		// Evasion against a straight shot or spray: whoever it is aimed at slips as it comes in, unless the caster is Hidden.
		FSimBodyShift Jink;
		if ((Delivery.Kind == ESimDeliveryKind::Bolt || Delivery.Kind == ESimDeliveryKind::Spray) && !Caster.HasStatus(ESimStatus::Hidden))
		{
			if (Aimed)
			{
				Jink = DrawJink(*Aimed, Rng);
			}
			if (Jink.IsSet())
			{
				FSimTrace Slip;
				Slip.Kind = ESimTraceKind::Jink;
				Slip.From = Aimed->Position;
				Slip.To = Jink.To;
				Slip.Metres = SimGeo::Distance(Slip.From, Slip.To);
				Slip.UnitId = Aimed->Id;
				OutResult.Traces.Add(Slip);
			}
		}

		switch (Delivery.Kind)
		{
		case ESimDeliveryKind::Bolt:
		{
			const double Angle = BaseAngle + DeliveryGauss(Rng) * Error;
			const double Length = (Reach + Caster.Radius) * SimFormulas::ShotOvershoot;
			const bool bBurst = Delivery.Burst > 0.0;
			FSimTrace Shot = DeliveryLine(State, ESimTraceKind::Shot, From, DeliveryDir(Angle), Length, SkipCaster, false,
				bBurst ? 0 : Delivery.Pierce, 100, NetFalloff, Caster.Radius, Rng, bBurst ? nullptr : &OutResult.Strikes, Jink,
				Delivery.PierceLoss, Delivery.bIgnoreCover, Delivery.bThroughWalls);
			OutResult.Traces.Add(Shot);
			if (bBurst)
			{
				// It goes off where it stopped, just short of whatever stopped it.
				const FSimPos Back = (Shot.From - Shot.To).Normal() * 0.05;
				DeliveryBurst(State, Delivery, Shot.To + Back, Rng, OutResult, &Caster);
			}
			break;
		}

		case ESimDeliveryKind::Spray:
		{
			const double Shared = DeliveryGauss(Rng) * Error;
			const double Cone = Delivery.Cone / DeliveryDegrees;
			const int32 Pellets = FMath::Max(1, Delivery.Pellets);
			for (int32 Index = 0; Index < Pellets; ++Index)
			{
				// Jittered across the cone: every pellet in its own slice, at a random spot in it.
				const double Slice = (Index + Rng.NextUnit()) / Pellets;
				const double Angle = BaseAngle + Shared + (Slice - 0.5) * Cone;
				OutResult.Traces.Add(DeliveryLine(State, ESimTraceKind::Pellet, From, DeliveryDir(Angle), Reach + Caster.Radius, SkipCaster,
					false, Delivery.Pierce, 100, NetFalloff, Caster.Radius, Rng, &OutResult.Strikes, Jink, Delivery.PierceLoss,
					Delivery.bIgnoreCover, Delivery.bThroughWalls));
			}
			break;
		}

		case ESimDeliveryKind::Lob:
		{
			// It comes down around the aim point: the error grows with the throw.
			const double Scatter = FMath::Max(AimDistance, 1.0) * Error;
			FSimPos Landing = Aim + FSimPos(DeliveryGauss(Rng), DeliveryGauss(Rng)) * Scatter;
			FSimPos Flight = Landing - From;
			const double FlightLength = Flight.Size();
			if (FlightLength > SimGeo::Epsilon)
			{
				// Over units and low walls, but not through a wall: it comes down against the wall instead.
				const FSimPos Dir = Flight / FlightLength;
				const double Clear = DeliveryClearLength(State, From, Dir, FlightLength);
				if (Clear < FlightLength - 1.0e-3)
				{
					Landing = From + Dir * FMath::Max(0.0, Clear - 0.05);
				}
			}
			FSimTrace Throw;
			Throw.Kind = ESimTraceKind::Lob;
			Throw.From = From;
			Throw.To = Landing;
			if (Delivery.Burst > 0.0)
			{
				OutResult.Traces.Add(Throw);
				DeliveryBurst(State, Delivery, Landing, Rng, OutResult, &Caster);
			}
			else
			{
				// A plain throw strikes whoever it lands on.
				OutResult.Landed = Landing;
				for (const FSimUnit& Unit : State.Units)
				{
					if (Unit.IsAlive() && Unit.Id != Caster.Id && DeliveryMayStrike(Delivery, &Caster, Unit) && SimGeo::Distance(Unit.Position, Landing) <= Unit.Radius)
					{
						FSimStrike Strike;
						Strike.UnitId = Unit.Id;
						OutResult.Strikes.Add(Strike);
						Throw.UnitId = Unit.Id;
						break;
					}
				}
				OutResult.Traces.Add(Throw);
			}
			break;
		}

		case ESimDeliveryKind::Drop:
		{
			// From above: it settles around the aim point (the error grows with the distance, as a throw's does) and
			// nothing on the way stops it. It stays on the board.
			const double Scatter = FMath::Max(AimDistance, 1.0) * Error;
			FSimPos Settled = Aim + FSimPos(DeliveryGauss(Rng), DeliveryGauss(Rng)) * Scatter;
			Settled = State.Grid.IsInBounds(Settled) ? Settled : Aim;
			const int32 Strikes = FMath::Max(1, Delivery.Strikes);
			for (int32 Index = 0; Index < Strikes; ++Index)
			{
				FSimPos Point = Settled;
				if (Delivery.Area > 0.0)
				{
					// Uniform over the storm's disc.
					const double Angle = Rng.Uniform(0.0, 2.0 * DeliveryPi);
					const double Distance = Delivery.Area * FMath::Sqrt(Rng.NextUnit());
					const FSimPos There = Settled + DeliveryDir(Angle) * Distance;
					Point = State.Grid.IsInBounds(There) ? There : Settled;
				}
				FSimTrace Strike;
				Strike.Kind = ESimTraceKind::Drop;
				Strike.From = Point;
				Strike.To = Point;
				if (Delivery.Burst > 0.0)
				{
					OutResult.Traces.Add(Strike);
					DeliveryBurst(State, Delivery, Point, Rng, OutResult, &Caster);
					continue;
				}
				// Whoever stands under it.
				for (const FSimUnit& Unit : State.Units)
				{
					if (Unit.IsAlive() && DeliveryMayStrike(Delivery, &Caster, Unit) && SimGeo::Distance(Unit.Position, Point) <= Unit.Radius)
					{
						FSimStrike Struck;
						Struck.UnitId = Unit.Id;
						OutResult.Strikes.Add(Struck);
						Strike.UnitId = Unit.Id;
						break;
					}
				}
				OutResult.Traces.Add(Strike);
			}
			// One strike: the preview shows where it came down; a storm shows every strike.
			OutResult.Landed = Strikes == 1 ? Settled : FSimPos::Unset();
			break;
		}

		case ESimDeliveryKind::Seek:
		{
			// Homes in: it reaches the unit it was cast at if the caster can see it, whatever stands between.
			FSimTrace Seek;
			Seek.Kind = ESimTraceKind::Arc;
			Seek.From = From;
			Seek.To = Aim;
			if (Aimed && Aimed->Id != Caster.Id && SimCombatMath::HasLineOfSight(State.Grid, From, Aimed->Position))
			{
				Seek.To = Aimed->Position;
				if (Delivery.Burst > 0.0)
				{
					// It blooms on the target: the target and everyone around it (with a clear line) are caught.
					OutResult.Traces.Add(Seek);
					DeliveryBurst(State, Delivery, Aimed->Position, Rng, OutResult, &Caster);
					break;
				}
				if (DeliveryMayStrike(Delivery, &Caster, *Aimed))
				{
					FSimStrike Struck;
					Struck.UnitId = Aimed->Id;
					OutResult.Strikes.Add(Struck);
					Seek.UnitId = Aimed->Id;
				}
			}
			OutResult.Traces.Add(Seek);
			break;
		}

		case ESimDeliveryKind::Nova:
		{
			if (Delivery.Burst > 0.0)
			{
				// A burst out from the caster: everyone within it with a clear line (the edge takes less).
				DeliveryBurst(State, Delivery, From, Rng, OutResult, &Caster, true, Delivery.Burst + Caster.Radius);
				OutResult.Landed = FSimPos::Unset();
				break;
			}
			// A spin: the weapon goes all the way round at its reach.
			const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Caster, ESimLoadout::Melee);
			const double BladeReach = Profile.IsValid() && !Profile.bRanged ? Profile.Range : SimGeo::MeleeReach;
			OutResult.Traces.Add(DeliveryBlade(State, Delivery, Caster, BladeReach, BaseAngle * DeliveryDegrees, 360.0, Rng, OutResult));
			OutResult.Landed = FSimPos::Unset();
			break;
		}

		case ESimDeliveryKind::Sweep:
		{
			// The blade sweeps the whole arc, centred on the aim, and every body in reach inside it takes the blow.
			const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Caster, ESimLoadout::Melee);
			double ArcDegrees = Delivery.Arc > 0.0 ? Delivery.Arc : (Profile.Weapon ? Profile.Weapon->SwingDegrees() : 90.0);
			if (Delivery.bHeavySweep && !(Profile.Weapon && Profile.Weapon->HasTag(ESimWeaponTags::Heavy)))
			{
				ArcDegrees = ArcDegrees * SimFormulas::LightSweepArcPercent / 100.0;
			}
			const double BladeReach = Profile.IsValid() && !Profile.bRanged ? Profile.Range : SimGeo::MeleeReach;
			FSimTrace Sweep = DeliveryBlade(State, Delivery, Caster, BladeReach, BaseAngle * DeliveryDegrees, ArcDegrees, Rng, OutResult);
			Sweep.To = Aim;
			OutResult.Traces.Add(Sweep);
			break;
		}

		default:
			break;
		}
	}

	void Preview(const FSimState& State, const FSimContent& Content, const FSimUnit& Caster, const FSimCardDef& Card, const FSimPos& Aim,
		int32 Casts, FSimCastPreview& OutPreview, int32 AimedId)
	{
		OutPreview = FSimCastPreview();
		OutPreview.Casts = FMath::Max(1, Casts);
		// A private stream seeded from the aim, so the same question always gets the same answer.
		const uint64 Seed = 0x9E3779B97F4A7C15ull ^ (uint64(Caster.Id) << 32) ^ uint64(FMath::RoundToInt(Aim.X * 100.0)) * 73856093ull
			^ uint64(FMath::RoundToInt(Aim.Y * 100.0)) * 19349663ull;
		FSimRng Rng(Seed, 17);
		TArray<int32> Seen;
		for (int32 Index = 0; Index < OutPreview.Casts; ++Index)
		{
			FSimCastResult Result;
			Cast(State, Content, Caster, Card, Aim, Rng, Result, AimedId);
			OutPreview.ErrorDegrees = Result.ErrorRadians * DeliveryDegrees;
			Seen.Reset();
			for (const FSimStrike& Strike : Result.Strikes)
			{
				OutPreview.DamageShare.FindOrAdd(Strike.UnitId) += Strike.DamagePercent / 100.0;
				if (!Seen.Contains(Strike.UnitId))
				{
					Seen.Add(Strike.UnitId);
					OutPreview.StruckChance.FindOrAdd(Strike.UnitId) += 1.0;
				}
			}
			if (Result.Strikes.Num() > 0)
			{
				OutPreview.FirstChance.FindOrAdd(Result.Strikes[0].UnitId) += 1.0;
			}
			if (Result.Landed.IsSet())
			{
				OutPreview.Ends.Add(Result.Landed);
			}
			else
			{
				for (const FSimTrace& Trace : Result.Traces)
				{
					if (Trace.Kind != ESimTraceKind::Jink)
					{
						OutPreview.Ends.Add(Trace.To);
					}
				}
			}
		}
		const double Scale = 1.0 / OutPreview.Casts;
		for (TPair<int32, double>& Pair : OutPreview.DamageShare) { Pair.Value *= Scale; }
		for (TPair<int32, double>& Pair : OutPreview.StruckChance) { Pair.Value *= Scale; }
		for (TPair<int32, double>& Pair : OutPreview.FirstChance) { Pair.Value *= Scale; }
	}

	void PreviewAttack(const FSimState& State, const FSimContent& Content, const FSimUnit& Attacker, const FSimUnit& Target,
		int32 Casts, FSimCastPreview& OutPreview)
	{
		OutPreview = FSimCastPreview();
		// The basic attack's loadout: the usual one if it reaches, else the other (a Guardian's javelin).
		ESimLoadout Loadout = ESimLoadout::Primary;
		SimCombatMath::BasicAttackLoadout(State, Content, Attacker, Target, ESimLoadout::Primary, Loadout);
		const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Attacker, Loadout);
		const bool bDazzled = Attacker.HasStatus(ESimStatus::Dazzled);
		if (!Profile.bRanged)
		{
			// Same sweep the rules use; Dazzled sends some swings wide.
			// The swing as aimed (the target standing still), then the odds over its jinks.
			const double Arc = Profile.Weapon ? Profile.Weapon->SwingDegrees() : 90.0;
			const FSimSwingResult Swing = SimDelivery::Swing(State, Attacker, Target, Profile.Range, Arc);
			OutPreview.Casts = 1;
			OutPreview.Ends.Add(Swing.Trace.To);
			const double Dazzle = bDazzled ? 1.0 - SimFormulas::DazzledSwingMissPercent / 100.0 : 1.0;
			if (Swing.StruckId == Target.Id)
			{
				const double Lands = Dazzle * (Attacker.HasStatus(ESimStatus::Hidden) ? 1.0 : SwingChance(State, Attacker, Target, Profile.Range, Arc));
				OutPreview.StruckChance.Add(Swing.StruckId, Lands);
				OutPreview.DamageShare.Add(Swing.StruckId, Lands);
				OutPreview.FirstChance.Add(Swing.StruckId, Lands);
			}
			else if (Swing.StruckId != INDEX_NONE)
			{
				OutPreview.StruckChance.Add(Swing.StruckId, Dazzle);
				OutPreview.DamageShare.Add(Swing.StruckId, Dazzle);
				OutPreview.FirstChance.Add(Swing.StruckId, Dazzle);
			}
			return;
		}
		OutPreview.Casts = FMath::Max(1, Casts);
		FSimAttackMods LoadoutMods;
		LoadoutMods.Loadout = Loadout;
		const int32 Accuracy = SimRules::AttackAccuracy(State, Content, Attacker, Target, LoadoutMods);
		const double Error = AimErrorRadians(Accuracy, AttackSpread(Profile, false) * ShooterSpread(Attacker), bDazzled);
		OutPreview.ErrorDegrees = Error * DeliveryDegrees;
		const double Range = FMath::Max(Profile.Range, SimGeo::Gap(Attacker, Target));
		const uint64 Seed = 0xC2B2AE3D27D4EB4Full ^ (uint64(Attacker.Id) << 32) ^ (uint64(Target.Id) * 2654435761ull)
			^ uint64(FMath::RoundToInt(Target.Position.X * 100.0)) * 73856093ull ^ uint64(FMath::RoundToInt(Attacker.Position.Y * 100.0)) * 19349663ull;
		FSimRng Rng(Seed, 23);
		TArray<int32> Struck;
		for (int32 Index = 0; Index < OutPreview.Casts; ++Index)
		{
			const FSimBodyShift Jink = Attacker.HasStatus(ESimStatus::Hidden) ? FSimBodyShift() : DrawJink(Target, Rng);
			const FSimTrace Trace = Shoot(State, Attacker, Target.Position, Range, Error, Rng, Struck, 0, Jink);
			OutPreview.Ends.Add(Trace.To);
			if (Struck.Num() > 0)
			{
				OutPreview.StruckChance.FindOrAdd(Struck[0]) += 1.0;
				OutPreview.DamageShare.FindOrAdd(Struck[0]) += 1.0;
				OutPreview.FirstChance.FindOrAdd(Struck[0]) += 1.0;
			}
		}
		const double Scale = 1.0 / OutPreview.Casts;
		for (TPair<int32, double>& Pair : OutPreview.DamageShare) { Pair.Value *= Scale; }
		for (TPair<int32, double>& Pair : OutPreview.StruckChance) { Pair.Value *= Scale; }
		for (TPair<int32, double>& Pair : OutPreview.FirstChance) { Pair.Value *= Scale; }
	}
}
