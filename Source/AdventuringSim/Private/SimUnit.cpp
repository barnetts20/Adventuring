// Adventuring - headless rules core.

#include "SimUnit.h"

#include "SimContent.h"
#include "SimFormulas.h"

namespace
{
	FName StonebloodTrait()
	{
		static const FName Name(TEXT("stoneblood"));
		return Name;
	}
}

bool FSimUnitFactory::Build(const FSimContent& Content, const FSimUnitTemplate& Template, int32 LevelOverride,
	FSimUnit& OutUnit, TArray<FString>& OutErrors)
{
	const int32 StartErrors = OutErrors.Num();
	const FString Where = FString::Printf(TEXT("unit '%s'"), *Template.Id.ToString());

	FSimUnit Unit;
	Unit.TemplateId = Template.Id;
	Unit.Name = Template.Name.IsEmpty() ? Template.Id.ToString() : Template.Name;
	Unit.Level = FMath::Clamp(LevelOverride > 0 ? LevelOverride : Template.Level, SimFormulas::MinLevel, SimFormulas::MaxLevel);
	Unit.Attributes = Template.Attributes;
	Unit.MainHand = Template.MainHand;
	Unit.OffHand = Template.OffHand;
	Unit.Armor = Template.Armor;
	Unit.Tags = Template.Tags;

	// ---- Class and race (heroes) ----
	const FSimClassDef* ClassDef = nullptr;
	const FSimRaceDef* RaceDef = nullptr;
	int32 BaseSpeed = 0;

	if (Template.IsHero())
	{
		Unit.bHero = true;
		Unit.Class = Template.Class;
		Unit.Race = Template.Race;

		ClassDef = Content.FindClass(Template.Class);
		if (!ClassDef)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: unknown class '%s'"), *Where, *Template.Class.ToString()));
		}

		RaceDef = Content.FindRace(Template.Race);
		if (!RaceDef)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: unknown race '%s'"), *Where, *Template.Race.ToString()));
		}

		if (RaceDef)
		{
			ESimAttribute PlusTwo = RaceDef->PlusTwo;
			ESimAttribute PlusOne = RaceDef->PlusOne;
			if (RaceDef->bFlexibleBonus)
			{
				if (!Template.RacePlusTwo.IsSet() || !Template.RacePlusOne.IsSet())
				{
					OutErrors.Add(FString::Printf(TEXT("%s: race '%s' needs racePlusTwo and racePlusOne"), *Where, *RaceDef->Id.ToString()));
				}
				else if (Template.RacePlusTwo.GetValue() == Template.RacePlusOne.GetValue())
				{
					OutErrors.Add(FString::Printf(TEXT("%s: racePlusTwo and racePlusOne must differ"), *Where));
				}
				else
				{
					PlusTwo = Template.RacePlusTwo.GetValue();
					PlusOne = Template.RacePlusOne.GetValue();
				}
			}
			Unit.Attributes.Add(PlusTwo, 2);
			Unit.Attributes.Add(PlusOne, 1);
			Unit.Size = RaceDef->Size;
			BaseSpeed = RaceDef->Speed;
		}

		if (ClassDef)
		{
			Unit.GoverningAttribute = ClassDef->GoverningAttribute;
		}
	}
	else
	{
		Unit.Tier = Template.Tier;
		Unit.Size = Template.Size;
		Unit.GoverningAttribute = Template.GoverningAttribute;
		BaseSpeed = SimFormulas::DefaultSpeedForSize(Template.Size);
	}

	// ---- Gear ----
	const FSimWeaponDef* MainHand = nullptr;
	const FSimWeaponDef* OffHand = nullptr;
	const FSimArmorDef* ArmorDef = nullptr;

	if (Template.MainHand.IsNone())
	{
		OutErrors.Add(FString::Printf(TEXT("%s: no mainHand weapon"), *Where));
	}
	else
	{
		MainHand = Content.FindWeapon(Template.MainHand);
		if (!MainHand)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: unknown weapon '%s'"), *Where, *Template.MainHand.ToString()));
		}
	}

	if (!Template.OffHand.IsNone())
	{
		OffHand = Content.FindWeapon(Template.OffHand);
		if (!OffHand)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: unknown off-hand '%s'"), *Where, *Template.OffHand.ToString()));
		}
		else if (MainHand && MainHand->HasTag(ESimWeaponTags::TwoHanded))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: '%s' is two-handed but an off-hand is equipped"), *Where, *MainHand->Id.ToString()));
		}
	}

	if (!Template.Armor.IsNone())
	{
		ArmorDef = Content.FindArmor(Template.Armor);
		if (!ArmorDef)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: unknown armor '%s'"), *Where, *Template.Armor.ToString()));
		}
	}

	if (OutErrors.Num() > StartErrors)
	{
		return false;
	}

	// ---- Derived stats ----
	const int32 MightMod = Unit.Attributes.Modifier(ESimAttribute::Might);
	const int32 AgilityMod = Unit.Attributes.Modifier(ESimAttribute::Agility);
	const int32 LuckMod = Unit.Attributes.Modifier(ESimAttribute::Luck);
	const int32 GoverningMod = Unit.Attributes.Modifier(Unit.GoverningAttribute);

	int32 ArmorValue = ArmorDef ? ArmorDef->Armor : 0;
	int32 EvasionAdjust = ArmorDef ? ArmorDef->EvasionAdjust : 0;
	int32 InitiativePenalty = ArmorDef ? ArmorDef->InitiativePenalty : 0;
	int32 MovePenalty = ArmorDef ? ArmorDef->MovePenalty : 0;

	// Dwarf (Stoneblood): heavy armor doesn't cost movement. The initiative cost stays.
	if (RaceDef && RaceDef->Trait == StonebloodTrait() && ArmorDef && ArmorDef->Category == ESimArmorCategory::Heavy)
	{
		MovePenalty = 0;
	}

	if (OffHand)
	{
		ArmorValue += OffHand->ArmorBonus;
	}

	FSimDerivedStats& Stats = Unit.Stats;
	Stats.Proficiency = SimFormulas::ProficiencyBonus(Unit.Level);
	Stats.MaxHP = ClassDef
		? SimFormulas::HeroMaxHP(ClassDef->BaseHP, ClassDef->HPGrowth, MightMod, Unit.Level)
		: SimFormulas::TierMaxHP(Unit.Tier, Unit.Level);
	Stats.Armor = ArmorValue;
	Stats.Evasion = SimFormulas::Evasion(AgilityMod, EvasionAdjust);
	Stats.Accuracy = SimFormulas::Accuracy(Unit.Level, GoverningMod);
	Stats.DamageBonus = GoverningMod;
	Stats.Speed = SimFormulas::Speed(BaseSpeed, AgilityMod, MovePenalty);
	Stats.InitiativeBonus = SimFormulas::InitiativeBonus(AgilityMod, InitiativePenalty);
	Stats.CritRangeMin = SimFormulas::CritRangeMin(LuckMod);

	if (Template.MaxHPOverride.IsSet())    { Stats.MaxHP = FMath::Max(1, Template.MaxHPOverride.GetValue()); }
	if (Template.ArmorOverride.IsSet())    { Stats.Armor = Template.ArmorOverride.GetValue(); }
	if (Template.EvasionOverride.IsSet())  { Stats.Evasion = Template.EvasionOverride.GetValue(); }
	if (Template.AccuracyOverride.IsSet()) { Stats.Accuracy = Template.AccuracyOverride.GetValue(); }
	if (Template.SpeedOverride.IsSet())    { Stats.Speed = FMath::Max(1, Template.SpeedOverride.GetValue()); }

	Unit.HP = Stats.MaxHP;
	Unit.Guard = 0;

	// ---- Deck and resource ----
	for (const FName CardId : Template.Deck)
	{
		if (!Content.FindCard(CardId))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: deck has unknown card '%s'"), *Where, *CardId.ToString()));
			return false;
		}
		Unit.Deck.AddUnique(CardId);
	}

	if (ClassDef)
	{
		Unit.Resource = ClassDef->Resource;
		Unit.ResourceMax = FMath::Max(0, ClassDef->ResourceMax + (ClassDef->bResourceMaxAddsModifier ? GoverningMod : 0));
		Unit.ResourceStart = ClassDef->ResourceStart;
		Unit.ResourcePerTurn = ClassDef->ResourcePerTurn;
		Unit.ResourceOnMeleeHit = ClassDef->ResourceOnMeleeHit;
		Unit.ResourceOnDamaged = ClassDef->ResourceOnDamaged;
	}
	else
	{
		Unit.Resource = Template.Resource;
		Unit.ResourceMax = FMath::Max(0, Template.ResourceMax);
		Unit.ResourceStart = Template.ResourceStart;
		Unit.ResourcePerTurn = Template.ResourcePerTurn;
		Unit.ResourceOnMeleeHit = Template.ResourceOnMeleeHit;
		Unit.ResourceOnDamaged = Template.ResourceOnDamaged;
	}
	if (ClassDef)
	{
		for (const ESimReaction Reaction : ClassDef->Reactions)
		{
			Unit.Reactions.AddUnique(Reaction);
		}
	}
	for (const ESimReaction Reaction : Template.Reactions)
	{
		Unit.Reactions.AddUnique(Reaction);
	}

	Unit.Path = Template.Path;
	if (Unit.Path == ESimPath::ProtectiveInstinct)
	{
		Unit.Reactions.AddUnique(ESimReaction::ProtectiveInstinct);
	}

	Unit.ResourceCurrent = Unit.ResourceStart < 0 ? Unit.ResourceMax : FMath::Clamp(Unit.ResourceStart, 0, Unit.ResourceMax);

	OutUnit = MoveTemp(Unit);
	return true;
}
