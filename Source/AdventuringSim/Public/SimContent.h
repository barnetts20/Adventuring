// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "Misc/Optional.h"
#include "SimAttributes.h"
#include "SimCardDefs.h"
#include "SimDice.h"
#include "SimTypes.h"

/**
 * Static content definitions, loaded from the SimData JSON files by FSimContentLoader.
 * These are read-only during a fight; runtime state lives in FSimState.
 */

struct ADVENTURINGSIM_API FSimWeaponDef
{
	FName Id;
	FString Name;
	FSimDice Damage;
	/** Damage when a Versatile weapon is used two-handed. Zero if not Versatile. */
	FSimDice TwoHandedDamage;
	ESimWeaponTags Tags = ESimWeaponTags::None;
	/** Melee reach or ranged distance in tiles. 1 = adjacent, 2 = Reach. */
	int32 Range = 1;
	/** Armor ignored on a hit ("Piercing 1"). */
	int32 Piercing = 0;
	/** Armor added while equipped (shields). */
	int32 ArmorBonus = 0;

	bool HasTag(ESimWeaponTags Tag) const { return EnumHasAnyFlags(Tags, Tag); }
	bool IsRanged() const { return HasTag(ESimWeaponTags::Ranged); }
};

struct ADVENTURINGSIM_API FSimArmorDef
{
	FName Id;
	FString Name;
	ESimArmorCategory Category = ESimArmorCategory::None;
	int32 Armor = 0;
	int32 EvasionAdjust = 0;
	/** Subtracted from initiative. */
	int32 InitiativePenalty = 0;
	/** Subtracted from speed in tiles. */
	int32 MovePenalty = 0;
};

struct ADVENTURINGSIM_API FSimClassDef
{
	FName Id;
	FString Name;
	ESimAttribute GoverningAttribute = ESimAttribute::Might;
	int32 BaseHP = 10;
	int32 HPGrowth = 4;
	/** Fury, Energy, Mana or Faith. Class-specific rules (fury from damage, and so on) arrive with step 6. */
	FName Resource;
	/** Pool cap: ResourceMax, plus the governing modifier when bResourceMaxAddsModifier (Energy = 3 + Agility). */
	int32 ResourceMax = 0;
	bool bResourceMaxAddsModifier = false;
	/** Amount at the start of each fight; -1 = full. */
	int32 ResourceStart = 0;
	/** Regained at the start of each of the unit's turns, up to the cap. */
	int32 ResourcePerTurn = 0;
	/** Gained when the unit lands melee damage (Fury). */
	int32 ResourceOnMeleeHit = 0;
	/** Gained when the unit takes damage, Guard included (Fury). */
	int32 ResourceOnDamaged = 0;
	/** Basic reactions every member of the class has (Warrior: Parry, Rogue: Dodge). */
	TArray<ESimReaction> Reactions;
};

struct ADVENTURINGSIM_API FSimRaceDef
{
	FName Id;
	FString Name;
	ESimSize Size = ESimSize::Medium;
	int32 Speed = 6;
	/** Humans: the +2 / +1 go wherever the template says. */
	bool bFlexibleBonus = false;
	ESimAttribute PlusTwo = ESimAttribute::Might;
	ESimAttribute PlusOne = ESimAttribute::Agility;
	/** Racial trait id, e.g. "stoneblood". Most traits are applied by later steps. */
	FName Trait;
};

/** A hero preset or a monster. Heroes have a class and race; monsters set their stats directly. */
struct ADVENTURINGSIM_API FSimUnitTemplate
{
	FName Id;
	FString Name;

	/** Heroes only. */
	FName Class;
	FName Race;
	/** Heroes with a flexible race (Human) choose where +2 and +1 go. */
	TOptional<ESimAttribute> RacePlusTwo;
	TOptional<ESimAttribute> RacePlusOne;

	/** Monsters only. Heroes take these from class and race. */
	ESimTier Tier = ESimTier::Standard;
	ESimAttribute GoverningAttribute = ESimAttribute::Might;
	ESimSize Size = ESimSize::Medium;

	int32 Level = 1;
	/** Base scores. For heroes these are the point-buy scores before race. */
	FSimAttributes Attributes;

	FName MainHand;
	FName OffHand;
	FName Armor;

	/** Optional hand-tuned overrides, mostly for monsters. */
	TOptional<int32> MaxHPOverride;
	TOptional<int32> ArmorOverride;
	TOptional<int32> EvasionOverride;
	TOptional<int32> AccuracyOverride;
	TOptional<int32> SpeedOverride;

	/** Archetype / role / creature tags, e.g. "Archetype.Guardian", "Creature.Goblinoid". */
	TArray<FName> Tags;

	/** Combat deck: card ids, one copy each (singleton rule). */
	TArray<FName> Deck;

	/** Extra built-in reactions: monster tricks. Path reactions come from Path. */
	TArray<ESimReaction> Reactions;

	/** Heroes: the class path chosen at creation. */
	ESimPath Path = ESimPath::None;

	/** Monsters only: a resource pool for monster cards that cost something. Heroes use their class's. */
	FName Resource;
	int32 ResourceMax = 0;
	int32 ResourceStart = 0;
	int32 ResourcePerTurn = 0;
	/** Monster Fury: gained on landing melee damage / on taking damage, like the warrior's. */
	int32 ResourceOnMeleeHit = 0;
	int32 ResourceOnDamaged = 0;

	bool IsHero() const { return !Class.IsNone(); }
};

struct ADVENTURINGSIM_API FSimPlacementDef
{
	FName Template;
	ESimTeam Team = ESimTeam::Enemy;
	/** X = column, Y = row (row 0 is the top line of the map). */
	FIntPoint Position = FIntPoint::ZeroValue;
	TOptional<int32> Level;
};

struct ADVENTURINGSIM_API FSimScenarioDef
{
	FName Id;
	FString Name;
	/** ASCII map, one string per row. See FSimGrid::FromAscii for the legend. */
	TArray<FString> MapRows;
	TArray<FSimPlacementDef> Placements;
	/** Draw rhythm: everyone draws 1 combat card every this many rounds (Cold makes it 4). */
	int32 DrawInterval = 3;
	/** Encounter difficulty, for the harness's targets (design doc, Metrics): Standard, Elite or Boss. */
	ESimTier Encounter = ESimTier::Standard;
};

/** Everything loaded from SimData. Lookups return nullptr when an id is unknown. */
struct ADVENTURINGSIM_API FSimContent
{
	TMap<FName, FSimWeaponDef> Weapons;
	TMap<FName, FSimArmorDef> Armors;
	TMap<FName, FSimClassDef> Classes;
	TMap<FName, FSimRaceDef> Races;
	TMap<FName, FSimUnitTemplate> Units;
	TMap<FName, FSimScenarioDef> Scenarios;
	TMap<FName, FSimCardDef> Cards;

	const FSimWeaponDef* FindWeapon(FName Id) const { return Weapons.Find(Id); }
	const FSimArmorDef* FindArmor(FName Id) const { return Armors.Find(Id); }
	const FSimClassDef* FindClass(FName Id) const { return Classes.Find(Id); }
	const FSimRaceDef* FindRace(FName Id) const { return Races.Find(Id); }
	const FSimUnitTemplate* FindUnit(FName Id) const { return Units.Find(Id); }
	const FSimScenarioDef* FindScenario(FName Id) const { return Scenarios.Find(Id); }
	const FSimCardDef* FindCard(FName Id) const { return Cards.Find(Id); }

	void Reset();
};
