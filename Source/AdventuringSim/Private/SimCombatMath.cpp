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
	FSimAttackProfile GetAttackProfile(const FSimContent& Content, const FSimUnit& Unit)
	{
		FSimAttackProfile Profile;
		const FSimWeaponDef* Weapon = Content.FindWeapon(Unit.MainHand);
		if (!Weapon)
		{
			return Profile;
		}

		Profile.Weapon = Weapon;
		Profile.Damage = Weapon->Damage;
		if (Weapon->HasTag(ESimWeaponTags::Versatile) && Unit.OffHand.IsNone() && !Weapon->TwoHandedDamage.IsZero())
		{
			Profile.Damage = Weapon->TwoHandedDamage;
		}
		Profile.Accuracy = Unit.Stats.Accuracy;
		Profile.DamageBonus = Unit.Stats.DamageBonus;
		Profile.Piercing = Weapon->Piercing;
		Profile.CritRangeMin = Unit.Stats.CritRangeMin;
		Profile.Range = FMath::Max(1, Weapon->Range);
		Profile.bRanged = Weapon->IsRanged();
		return Profile;
	}

	FSimAttackRoll ResolveAttackRoll(int32 Natural, int32 AccuracyTotal, int32 Evasion, int32 CritRangeMin)
	{
		FSimAttackRoll Result;
		Result.Natural = Natural;
		Result.Total = Natural + AccuracyTotal;
		Result.Evasion = Evasion;

		if (Natural <= SimFormulas::AutoMissRoll)
		{
			return Result;
		}
		if (Natural >= CritRangeMin)
		{
			Result.bHit = true;
			Result.bCrit = true;
			return Result;
		}
		Result.bHit = Result.Total >= Evasion;
		return Result;
	}

	int32 RollDamage(const FSimAttackProfile& Profile, bool bCrit, FSimRng& Rng)
	{
		const FSimDice& Dice = Profile.Damage;
		int32 Total = 0;
		if (Dice.Count > 0)
		{
			Total += Rng.RollDice(Dice.Count, Dice.Sides);
			if (bCrit)
			{
				Total += Rng.RollDice(Dice.Count, Dice.Sides);
			}
		}
		Total += Dice.Bonus + Profile.DamageBonus;
		return FMath::Max(0, Total);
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

	void TraceLine(const FIntPoint& From, const FIntPoint& To, TArray<FIntPoint>& OutTiles)
	{
		OutTiles.Reset();
		int32 X = From.X;
		int32 Y = From.Y;
		const int32 DX = FMath::Abs(To.X - From.X);
		const int32 DY = -FMath::Abs(To.Y - From.Y);
		const int32 SX = From.X < To.X ? 1 : -1;
		const int32 SY = From.Y < To.Y ? 1 : -1;
		int32 Error = DX + DY;

		while (!(X == To.X && Y == To.Y))
		{
			const int32 E2 = 2 * Error;
			if (E2 >= DY)
			{
				Error += DY;
				X += SX;
			}
			if (E2 <= DX)
			{
				Error += DX;
				Y += SY;
			}
			if (!(X == To.X && Y == To.Y))
			{
				OutTiles.Add(FIntPoint(X, Y));
			}
		}
	}

	bool HasLineOfSight(const FSimGrid& Grid, const FIntPoint& From, const FIntPoint& To)
	{
		TArray<FIntPoint> Tiles;
		TraceLine(From, To, Tiles);
		for (const FIntPoint& Tile : Tiles)
		{
			if (!Grid.IsInBounds(Tile) || Grid.GetTile(Tile).BlocksSight())
			{
				return false;
			}
		}
		return true;
	}

	bool HasCover(const FSimGrid& Grid, const FIntPoint& From, const FIntPoint& To)
	{
		TArray<FIntPoint> Tiles;
		TraceLine(From, To, Tiles);
		for (const FIntPoint& Tile : Tiles)
		{
			if (Grid.IsInBounds(Tile) && Grid.GetTile(Tile).GivesCover() && FSimGrid::Distance(Tile, To) <= 1)
			{
				return true;
			}
		}
		return false;
	}

	bool IsEngaged(const FSimState& State, const FSimUnit& Unit)
	{
		for (const FSimUnit& Other : State.Units)
		{
			if (Other.IsAlive() && Other.Team != Unit.Team && Other.Team != ESimTeam::Neutral
				&& FSimGrid::Distance(Other.Position, Unit.Position) <= 1)
			{
				return true;
			}
		}
		return false;
	}

	bool CanAttackFrom(const FSimState& State, const FSimAttackProfile& Profile, const FSimUnit& Attacker,
		const FIntPoint& Position, const FSimUnit& Target)
	{
		if (!Profile.IsValid() || !Attacker.IsAlive() || !Target.IsAlive() || Attacker.Id == Target.Id)
		{
			return false;
		}
		if (Attacker.Team == Target.Team)
		{
			return false;
		}

		const int32 Distance = FSimGrid::Distance(Position, Target.Position);
		if (Distance < 1 || Distance > Profile.Range)
		{
			return false;
		}
		if (Target.HasStatus(ESimStatus::Hidden) && Distance > 1)
		{
			return false;
		}
		// Melee reach 2 still needs sight past walls; adjacent melee always connects.
		return Distance == 1 || HasLineOfSight(State.Grid, Position, Target.Position);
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

	double HitChance(int32 Accuracy, int32 Evasion, int32 CritRangeMin)
	{
		int32 Hits = 0;
		for (int32 Natural = 1; Natural <= 20; ++Natural)
		{
			Hits += ResolveAttackRoll(Natural, Accuracy, Evasion, CritRangeMin).bHit ? 1 : 0;
		}
		return Hits / 20.0;
	}

	double CritChance(int32 CritRangeMin)
	{
		return FMath::Clamp(21 - CritRangeMin, 0, 20) / 20.0;
	}
}
