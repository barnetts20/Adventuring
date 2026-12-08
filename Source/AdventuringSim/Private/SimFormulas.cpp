// Adventuring - headless rules core.

#include "SimFormulas.h"

#include "SimGeo.h"

namespace SimFormulas
{
	int32 AttributeModifier(int32 Score)
	{
		// Floor division so odd scores below 10 round down (9 -> -1).
		const int32 Delta = Score - 10;
		return Delta >= 0 ? Delta / 2 : -((-Delta + 1) / 2);
	}

	int32 ProficiencyBonus(int32 Level)
	{
		const int32 Clamped = FMath::Clamp(Level, MinLevel, MaxLevel);
		return 2 + (Clamped - 1) / 4;
	}

	int32 PointBuyCost(int32 Score)
	{
		static const int32 Costs[] = { 0, 1, 2, 3, 4, 5, 7, 9 }; // scores 8..15
		if (Score < PointBuyMinScore || Score > PointBuyMaxScore)
		{
			return -1;
		}
		return Costs[Score - PointBuyMinScore];
	}

	int32 HeroMaxHP(int32 ClassBaseHP, int32 ClassGrowth, int32 MightModifier, int32 Level)
	{
		const int32 Clamped = FMath::Clamp(Level, MinLevel, MaxLevel);
		const int32 FirstLevel = ClassBaseHP + 3 * MightModifier;
		const int32 PerLevel = FMath::Max(1, ClassGrowth + MightModifier);
		return FMath::Max(1, FirstLevel + (Clamped - 1) * PerLevel);
	}

	int32 TierMaxHP(ESimTier Tier, int32 Level)
	{
		struct FAnchors
		{
			int32 L1;
			int32 L10;
			int32 L20;
		};

		FAnchors Anchors = { 0, 0, 0 };
		switch (Tier)
		{
		case ESimTier::Minion:   return 1;
		case ESimTier::Standard: Anchors = { 15, 37, 62 }; break; // pass 17 (Haste, Evoker area spells): was 12 / 30 / 50, Standard fights took 3.7 rounds
		case ESimTier::Elite:    Anchors = { 35, 90, 150 }; break;
		case ESimTier::Boss:     Anchors = { 72, 198, 360 }; break;
		default:                 return 1;
		}

		const int32 Clamped = FMath::Clamp(Level, MinLevel, MaxLevel);
		if (Clamped <= 10)
		{
			const double Alpha = (Clamped - 1) / 9.0;
			return FMath::RoundToInt(FMath::Lerp(static_cast<double>(Anchors.L1), static_cast<double>(Anchors.L10), Alpha));
		}
		const double Alpha = (Clamped - 10) / 10.0;
		return FMath::RoundToInt(FMath::Lerp(static_cast<double>(Anchors.L10), static_cast<double>(Anchors.L20), Alpha));
	}

	int32 AttacksPerAction(int32 Level)
	{
		return 1 + (Level >= 5 ? 1 : 0) + (Level >= 11 ? 1 : 0) + (Level >= 17 ? 1 : 0);
	}

	int32 PathBonusWeaponDice(ESimPath Path, int32 Level)
	{
		return Path == ESimPath::SteadyAim ? SteadyAimWeaponDice : 0;
	}

	int32 SneakDice(int32 Level)
	{
		return 2 + (Level >= 5 ? 1 : 0) + (Level >= 11 ? 1 : 0);
	}

	int32 PathEmpowerCap(int32 Level)
	{
		return 1 + (Level >= 5 ? 1 : 0) + (Level >= 11 ? 1 : 0);
	}

	int32 OverchannelCap(int32 Level)
	{
		return 2 + (Level >= 5 ? 1 : 0) + (Level >= 11 ? 1 : 0);
	}

	int32 MenderHealDice(int32 Level)
	{
		return 1 + (Level >= 5 ? 1 : 0) + (Level >= 11 ? 1 : 0);
	}

	int32 TierDamageBonus(ESimTier Tier, int32 Level)
	{
		const int32 Steps = FMath::Clamp(Level, MinLevel, MaxLevel) - 1;
		switch (Tier)
		{
		case ESimTier::Minion:   return Steps / 2;
		case ESimTier::Standard: return 4 + Steps;           // tuning passes 3 and 6: party HP left ran above 70%; pass 14 +1 (backline pass); pass 16 +1 (Enchanter pass: HP left 71%); pass 17 +1 (HP left 72%)
		case ESimTier::Elite:    return 2 + (5 * Steps) / 4; // pass 17 +1
		case ESimTier::Boss:     return 9 + (5 * Steps) / 4; // pass 18 (spell tiers, Evoker starter deck) 9; pass 17 (Haste, Charm, Evoker area spells): 82% Mix Boss wins at +8, 10 there. Pass 15 (combos): 79.9% at +6, 70.4% at +8. Pass 14 (backline pass): 83.7% at +4, 70.2% at +6. Passes 12-14: 88 to 90%, 80% at +2, 64% at +5; +3 for the one-of-each parties (56%); +4 once the Mender heals (76% at +3)
		default:                 return 0;
		}
	}

	int32 Evasion(int32 AgilityModifier, int32 ArmorEvasionAdjust, int32 OtherBonus)
	{
		return BaseEvasion + AgilityModifier + ArmorEvasionAdjust + OtherBonus;
	}

	int32 Accuracy(int32 Level, int32 GoverningModifier, int32 GearBonus)
	{
		return ProficiencyBonus(Level) + GoverningModifier + GearBonus;
	}

	double Speed(double BaseSpeed, int32 AgilityModifier, double ArmorMovePenalty)
	{
		return FMath::Max(SimGeo::TileSize, BaseSpeed + SimGeo::TileSize * (AgilityModifier / 2) - ArmorMovePenalty);
	}

	int32 InitiativeBonus(int32 AgilityModifier, int32 ArmorInitiativePenalty)
	{
		return AgilityModifier - ArmorInitiativePenalty;
	}

	int32 CritChance(int32 LuckModifier)
	{
		return BaseCritPercent + PercentPerPoint * (FMath::Max(0, LuckModifier) / 2);
	}

	int32 BraceGuard(int32 Proficiency)
	{
		return FMath::Max(1, Proficiency);
	}

	int32 MitigatedDamage(int32 RawDamage, int32 Armor, int32 Piercing)
	{
		const int32 EffectiveArmor = FMath::Max(0, Armor - Piercing);
		return FMath::Max(1, FMath::Max(RawDamage - EffectiveArmor, RawDamage / 3));
	}

	double DefaultSpeedForSize(ESimSize Size)
	{
		switch (Size)
		{
		case ESimSize::Small:  return 7.5;
		case ESimSize::Large:  return 9.0;
		case ESimSize::Medium:
		default:               return 9.0;
		}
	}

	int32 ForewarnExtraRolls(int32 OracleLevel)
	{
		return OracleLevel >= 11 ? 3 : (OracleLevel >= 6 ? 2 : 1);
	}
}
