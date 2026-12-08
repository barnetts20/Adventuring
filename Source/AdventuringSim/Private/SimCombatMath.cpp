// Adventuring - headless rules core.

#include "SimCombatMath.h"

#include "SimContent.h"
#include "SimFormulas.h"
#include "SimGrid.h"
#include "SimRng.h"
#include "SimState.h"
#include "SimUnit.h"

namespace SimCombatMath
{
	const FSimWeaponDef* MeleeWeapon(const FSimContent& Content, const FSimUnit& Unit)
	{
		const FSimWeaponDef* Main = Content.FindWeapon(Unit.MainHand);
		return Main && !Main->IsRanged() ? Main : nullptr;
	}

	const FSimWeaponDef* RangedWeapon(const FSimContent& Content, const FSimUnit& Unit)
	{
		if (!Unit.Ranged.IsNone())
		{
			if (const FSimWeaponDef* Slot = Content.FindWeapon(Unit.Ranged))
			{
				return Slot;
			}
		}
		const FSimWeaponDef* Main = Content.FindWeapon(Unit.MainHand);
		return Main && Main->IsRanged() ? Main : nullptr;
	}

	ESimLoadout PrimaryLoadout(const FSimContent& Content, const FSimUnit& Unit)
	{
		const bool bMelee = MeleeWeapon(Content, Unit) != nullptr;
		const bool bRanged = RangedWeapon(Content, Unit) != nullptr;
		if (bMelee && bRanged)
		{
			return Unit.bPreferRanged ? ESimLoadout::Ranged : ESimLoadout::Melee;
		}
		return bRanged ? ESimLoadout::Ranged : ESimLoadout::Melee;
	}

	bool HasLoadout(const FSimContent& Content, const FSimUnit& Unit, ESimLoadout Loadout)
	{
		switch (Loadout)
		{
		case ESimLoadout::Melee:  return MeleeWeapon(Content, Unit) != nullptr;
		case ESimLoadout::Ranged: return RangedWeapon(Content, Unit) != nullptr;
		default:                  return MeleeWeapon(Content, Unit) || RangedWeapon(Content, Unit);
		}
	}

	ESimWeaponTags GearTags(const FSimContent& Content, const FSimUnit& Unit)
	{
		ESimWeaponTags Gear = ESimWeaponTags::None;
		for (const FName Id : { Unit.MainHand, Unit.OffHand, Unit.Ranged })
		{
			if (const FSimWeaponDef* Weapon = Id.IsNone() ? nullptr : Content.FindWeapon(Id))
			{
				Gear |= Weapon->Tags;
			}
		}
		return Gear;
	}

	FSimAttackProfile GetAttackProfile(const FSimContent& Content, const FSimUnit& Unit, ESimLoadout Loadout)
	{
		FSimAttackProfile Profile;
		if (Loadout == ESimLoadout::Primary)
		{
			Loadout = PrimaryLoadout(Content, Unit);
		}
		const FSimWeaponDef* Melee = MeleeWeapon(Content, Unit);
		const FSimWeaponDef* Ranged = RangedWeapon(Content, Unit);
		if (Loadout == ESimLoadout::Ranged ? !Ranged : !Melee)
		{
			Loadout = Loadout == ESimLoadout::Ranged ? ESimLoadout::Melee : ESimLoadout::Ranged; // fall back to what it has
		}
		const FSimWeaponDef* Weapon = Loadout == ESimLoadout::Ranged ? Ranged : Melee;
		if (!Weapon)
		{
			return Profile;
		}

		Profile.Weapon = Weapon;
		Profile.Loadout = Loadout;
		Profile.Damage = Weapon->Damage;
		if (Loadout == ESimLoadout::Melee && Weapon->HasTag(ESimWeaponTags::Versatile) && Unit.OffHand.IsNone() && !Weapon->TwoHandedDamage.IsZero())
		{
			Profile.Damage = Weapon->TwoHandedDamage;
		}
		Profile.Accuracy = Unit.Stats.Accuracy;
		Profile.DamageBonus = Unit.Stats.DamageBonus;
		Profile.Piercing = Weapon->Piercing;
		Profile.CritChance = Unit.Stats.CritChance;
		Profile.Range = FMath::Max(SimGeo::MeleeReach, Weapon->Range);
		Profile.bRanged = Weapon->IsRanged();
		if (Loadout == ESimLoadout::Ranged && !Weapon->IsRanged())
		{
			// A thrown weapon carried for throwing (javelins, throwing axes).
			Profile.bRanged = true;
			Profile.bThrown = true;
			Profile.Range = FMath::Max(SimGeo::MeleeReach, Weapon->ThrowRange);
		}
		return Profile;
	}

	bool BasicAttackLoadout(const FSimState& State, const FSimContent& Content, const FSimUnit& Unit,
		const FSimUnit& Target, ESimLoadout Wanted, ESimLoadout& OutLoadout)
	{
		if (Wanted != ESimLoadout::Primary)
		{
			OutLoadout = Wanted;
			return HasLoadout(Content, Unit, Wanted) && CanAttackFrom(State, GetAttackProfile(Content, Unit, Wanted), Unit, Unit.Position, Target);
		}
		const ESimLoadout Usual = PrimaryLoadout(Content, Unit);
		const ESimLoadout Other = Usual == ESimLoadout::Melee ? ESimLoadout::Ranged : ESimLoadout::Melee;
		for (const ESimLoadout Try : { Usual, Other })
		{
			if (HasLoadout(Content, Unit, Try) && CanAttackFrom(State, GetAttackProfile(Content, Unit, Try), Unit, Unit.Position, Target))
			{
				OutLoadout = Try;
				return true;
			}
		}
		OutLoadout = Usual;
		return false;
	}

	FSimPos StepToward(const FSimPos& From, const FSimPos& To)
	{
		return SimGeo::Direction(From, To);
	}

	bool IsBehind(const FSimUnit& Target, const FSimPos& From)
	{
		if (Target.Facing.IsZero())
		{
			return false;
		}
		const FSimPos Toward = StepToward(Target.Position, From);
		if (Toward.IsZero())
		{
			return false;
		}
		// cos(112.5 degrees): anything further round than that is the rear wedge.
		static const double RearCos = FMath::Cos(RearArcDegrees * 3.14159265358979323846 / 180.0);
		return Target.Facing.Normal().Dot(Toward) < RearCos - SimGeo::Epsilon;
	}

	bool GetOffHandDamage(const FSimContent& Content, const FSimUnit& Unit, FSimRange& OutDamage)
	{
		const FSimWeaponDef* Main = Content.FindWeapon(Unit.MainHand);
		const FSimWeaponDef* Off = Unit.OffHand.IsNone() ? nullptr : Content.FindWeapon(Unit.OffHand);
		if (!Main || !Off || Main->IsRanged() || !Main->HasTag(ESimWeaponTags::Light) || !Off->HasTag(ESimWeaponTags::Light)
			|| !Off->Damage.IsPositive())
		{
			return false;
		}
		OutDamage = Off->Damage;
		return true;
	}

	int32 HitChancePercent(int32 AccuracyTotal, int32 Evasion)
	{
		return FMath::Clamp(SimFormulas::HitPercentBase + SimFormulas::PercentPerPoint * (AccuracyTotal - Evasion),
			SimFormulas::MinHitPercent, SimFormulas::MaxHitPercent);
	}

	FSimAttackRoll ResolveAttackRoll(int32 Roll, int32 AccuracyTotal, int32 Evasion, int32 CritChance)
	{
		FSimAttackRoll Result;
		Result.Roll = Roll;
		Result.HitChance = 100;
		Result.Accuracy = AccuracyTotal;
		Result.Evasion = Evasion;
		// Collision combat: a blow that connected lands. Roll 0 is one an ability turned aside (Forewarn).
		Result.bHit = Roll > 0;
		Result.bCrit = Result.bHit && Roll > 100 - CritChance;
		return Result;
	}

	int32 RollDamage(const FSimAttackProfile& Profile, bool bCrit, FSimRng& Rng)
	{
		double Total = Profile.Damage.Roll(Rng) * (bCrit ? Profile.CritMultiplier : 1.0);
		Total += Profile.DamageBonus;
		return FMath::Max(0, SimRange::Whole(Total));
	}

	FSimDamageResult ApplyDamage(FSimUnit& Target, int32 Damage)
	{
		FSimDamageResult Result;
		Result.Dealt = FMath::Max(0, Damage);

		const int32 Absorbed = FMath::Min(Target.Guard, Result.Dealt);
		Target.Guard -= Absorbed;
		Result.AbsorbedByGuard = Absorbed;

		const bool bWasAlive = Target.IsAlive();
		Result.HPLost = FMath::Min(Target.HP, Result.Dealt - Absorbed);
		Target.HP -= Result.HPLost;
		Result.bDowned = bWasAlive && !Target.IsAlive();
		return Result;
	}

	bool HasLineOfSight(const FSimGrid& Grid, const FSimPos& From, const FSimPos& To)
	{
		return Grid.HasSightLine(From, To);
	}

	bool HasCover(const FSimGrid& Grid, const FSimPos& From, const FSimPos& To)
	{
		return Grid.HasCoverAlong(From, To);
	}

	bool IsEngaged(const FSimState& State, const FSimUnit& Unit)
	{
		for (const FSimUnit& Other : State.Units)
		{
			if (Other.IsAlive() && Other.Team != Unit.Team && Other.Team != ESimTeam::Neutral && Other.Id != Unit.Id
				&& SimGeo::Adjacent(Other, Unit))
			{
				return true;
			}
		}
		return false;
	}

	bool CanAttackFrom(const FSimState& State, const FSimAttackProfile& Profile, const FSimUnit& Attacker,
		const FSimPos& Position, const FSimUnit& Target)
	{
		if (!Profile.IsValid() || !Attacker.IsAlive() || !Target.IsAlive() || Attacker.Id == Target.Id)
		{
			return false;
		}
		// Charmed and Confused units may go after their forced target, whichever side it is on.
		if (Attacker.Team == Target.Team && !(Attacker.Budget.bForcedTurn && Attacker.Budget.ForcedTargetId == Target.Id))
		{
			return false;
		}

		const double Gap = SimGeo::GapFrom(Attacker, Position, Target);
		if (!SimGeo::Within(Gap, Profile.Range))
		{
			return false;
		}
		const bool bAdjacent = SimGeo::Within(Gap, SimGeo::MeleeReach);
		if (Target.HasStatus(ESimStatus::Hidden) && !bAdjacent)
		{
			return false;
		}
		// Reach and ranged attacks need sight past walls; adjacent melee always connects.
		return bAdjacent || HasLineOfSight(State.Grid, Position, Target.Position);
	}

	bool InGuardianZone(const FSimState& State, const FSimUnit& Attacker, const FSimUnit& Target)
	{
		if (Attacker.Tier == ESimTier::Boss)
		{
			return false;
		}
		for (const FSimUnit& Other : State.Units)
		{
			// It holds an attacker standing next to the Guardian, and covers an ally standing next to it
			// (synergy: the Magus behind the Guardian).
			const bool bHoldsAttacker = SimGeo::Adjacent(Other, Attacker);
			const bool bCoversTarget = Other.Team == Target.Team && SimGeo::Adjacent(Other, Target);
			if (Other.Path == ESimPath::ProtectiveInstinct && Other.Id != Target.Id && Other.Id != Attacker.Id
				&& Other.IsAlive() && !Other.LosesTurns()
				&& Other.Team != Attacker.Team && Other.Team != ESimTeam::Neutral
				&& (bHoldsAttacker || bCoversTarget))
			{
				return true;
			}
		}
		return false;
	}

	bool IsExposedFor(const FSimUnit& Attacker, const FSimUnit& Target, bool bWeaponAttack)
	{
		const FSimStatusInstance* Exposed = Target.FindStatus(ESimStatus::Exposed);
		return bWeaponAttack && Exposed && Exposed->SourceId != Attacker.Id;
	}

	bool IsHeldFor(const FSimState& State, const FSimUnit& Attacker, const FSimUnit& Target)
	{
		for (const FSimStatusInstance& Instance : Target.Statuses)
		{
			if (Instance.Status != ESimStatus::Slowed && Instance.Status != ESimStatus::Rooted && Instance.Status != ESimStatus::Stunned
				&& Instance.Status != ESimStatus::Asleep && Instance.Status != ESimStatus::Polymorphed)
			{
				continue;
			}
			const FSimUnit* Source = State.FindUnit(Instance.SourceId);
			if (Source && Source->Id != Attacker.Id && Source->Team == Attacker.Team)
			{
				return true;
			}
		}
		return false;
	}

	bool IsComboTargetFor(const FSimState& State, const FSimUnit& Attacker, const FSimUnit& Target, bool bWeaponAttack)
	{
		return IsExposedFor(Attacker, Target, bWeaponAttack) || IsHeldFor(State, Attacker, Target);
	}

	bool IsSetUpFor(const FSimUnit& Unit, const FSimUnit& Target)
	{
		switch (Unit.Path)
		{
		case ESimPath::ExploitOpening: return Target.HasStatus(ESimStatus::Rooted) || Target.LosesTurns();
		case ESimPath::SteadyAim:      return Target.HasStatus(ESimStatus::Marked) || Target.HasStatus(ESimStatus::Slowed);
		default:                       return false;
		}
	}

	double DamageKindScale(const FSimUnit& Target, ESimDamageKind Kind)
	{
		const uint8 Bit = static_cast<uint8>(1 << static_cast<int32>(Kind));
		const bool bResist = (Target.ResistKinds & Bit) != 0;
		const bool bVulnerable = (Target.VulnerableKinds & Bit) != 0;
		return bResist == bVulnerable ? 1.0 : (bResist ? 0.5 : 1.5);
	}

	int32 TypedDamage(const FSimUnit& Target, ESimDamageKind Kind, int32 Raw)
	{
		const double Scale = DamageKindScale(Target, Kind);
		if (Raw <= 0 || Scale == 1.0)
		{
			return Raw;
		}
		return Scale < 1.0 ? Raw / 2 : Raw + Raw / 2;
	}

	int32 BlindedPenalty(const FSimUnit& Unit)
	{
		const FSimStatusInstance* Blind = Unit.FindStatus(ESimStatus::Blinded);
		return Blind ? (Blind->Magnitude > 0 ? Blind->Magnitude : SimFormulas::BlindedDefaultPenalty) : 0;
	}

	int32 GetTauntSourceId(const FSimState& State, const FSimUnit& Unit)
	{
		const FSimStatusInstance* Taunt = Unit.FindStatus(ESimStatus::Taunted);
		if (!Taunt)
		{
			return INDEX_NONE;
		}
		const FSimUnit* Source = State.FindUnit(Taunt->SourceId);
		return (Source && Source->IsAlive()) ? Source->Id : INDEX_NONE;
	}

	double HitChance(int32 Accuracy, int32 Evasion, int32 CritChancePercent)
	{
		const int32 Percent = FMath::Max(HitChancePercent(Accuracy, Evasion), FMath::Min(CritChancePercent, 100 - SimFormulas::MinHitPercent));
		return Percent / 100.0;
	}

	double CritChance(int32 CritChancePercent)
	{
		return FMath::Clamp(CritChancePercent, 0, 100 - SimFormulas::MinHitPercent) / 100.0;
	}
}
