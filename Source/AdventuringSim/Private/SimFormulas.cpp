// Adventuring - headless rules core.

#include "SimFormulas.h"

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
		case ESimTier::Standard: Anchors = { 12, 30, 50 }; break;
		case ESimTier::Elite:    Anchors = { 35, 90, 150 }; break;
		case ESimTier::Boss:     Anchors = { 80, 220, 400 }; break;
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

	int32 Evasion(int32 AgilityModifier, int32 ArmorEvasionAdjust, int32 OtherBonus)
	{
		return BaseEvasion + AgilityModifier + ArmorEvasionAdjust + OtherBonus;
	}

	int32 Accuracy(int32 Level, int32 GoverningModifier, int32 GearBonus)
	{
		return ProficiencyBonus(Level) + GoverningModifier + GearBonus;
	}

	int32 Speed(int32 BaseSpeed, int32 AgilityModifier, int32 ArmorMovePenalty)
	{
		return FMath::Max(1, BaseSpeed + AgilityModifier / 2 - ArmorMovePenalty);
	}

	int32 InitiativeBonus(int32 AgilityModifier, int32 ArmorInitiativePenalty)
	{
		return AgilityModifier - ArmorInitiativePenalty;
	}

	int32 CritRangeMin(int32 LuckModifier)
	{
		return BaseCritRange - FMath::Max(0, LuckModifier) / 2;
	}

	int32 BraceGuard(int32 Proficiency)
	{
		return FMath::Max(1, Proficiency);
	}

	int32 MitigatedDamage(int32 RawDamage, int32 Armor, int32 Piercing)
	{
		const int32 EffectiveArmor = FMath::Max(0, Armor - Piercing);
		return FMath::Max(1, RawDamage - EffectiveArmor);
	}

	int32 DefaultSpeedForSize(ESimSize Size)
	{
		switch (Size)
		{
		case ESimSize::Small:  return 5;
		case ESimSize::Large:  return 6;
		case ESimSize::Medium:
		default:               return 6;
		}
	}
}
