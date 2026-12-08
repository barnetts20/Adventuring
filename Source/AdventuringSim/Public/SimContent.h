// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "Misc/Optional.h"
#include "SimAttributes.h"
#include "SimGeo.h"
#include "SimCardDefs.h"
#include "SimRange.h"
#include "SimTypes.h"

/**
 * Static content definitions, loaded from the SimData JSON files by FSimContentLoader.
 * These are read-only during a fight; runtime state lives in FSimState.
 */

struct ADVENTURINGSIM_API FSimWeaponDef
{
	FName Id;
	FString Name;
	FSimRange Damage;
	/** Damage when a Versatile weapon is used two-handed. Zero if not Versatile. */
	FSimRange TwoHandedDamage;
	ESimWeaponTags Tags = ESimWeaponTags::None;
	/** Melee reach or ranged distance in metres, edge to edge. 1.5 = adjacent, 3 = Reach. */
	double Range = 1.5;
	/** A Thrown weapon in the ranged slot (javelins, throwing axes): how far it's thrown, edge to edge ("throwRange"). */
	double ThrowRange = 6.0;
	/** Armor ignored on a hit ("Piercing 1"). */
	int32 Piercing = 0;
	/** Armor added while equipped (shields). */
	int32 ArmorBonus = 0;
	/**
	 * Melee swing (collision combat): the sweep in degrees ("arc"). 0 is a thrust in a straight line. Negative = from
	 * the tags (SwingDegrees): Reach weapons thrust, Heavy ones sweep 120, Light ones 70, the rest 90.
	 */
	double SwingArc = -1.0;

	double SwingDegrees() const
	{
		if (SwingArc >= 0.0) { return SwingArc; }
		if (HasTag(ESimWeaponTags::Reach)) { return 0.0; }
		if (HasTag(ESimWeaponTags::Heavy)) { return 120.0; }
		if (HasTag(ESimWeaponTags::Light)) { return 70.0; }
		return 90.0;
	}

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
	/** Metres of speed lost ("movePenalty"). */
	double MovePenalty = 0.0;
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
	/** The governing modifier counts this many times toward the cap (Mana = 6 + 2 x Wits). */
	int32 ResourceMaxModifierScale = 1;
	/** Amount at the start of each fight; -1 = full. */
	int32 ResourceStart = 0;
	/** Regained at the start of each of the unit's turns, up to the cap. */
	int32 ResourcePerTurn = 0;
	/** Gained when the unit lands melee damage (Fury). */
	int32 ResourceOnMeleeHit = 0;
	/** Gained when the unit takes damage, Guard included (Fury). */
	int32 ResourceOnDamaged = 0;
	/** Faith: gained when the unit or a nearby ally takes damage, and when its cards heal or Guard an ally. */
	int32 ResourceOnAllyDamaged = 0;
	int32 ResourceOnSupport = 0;
	/** Basic reactions every member of the class has (Warrior: Parry, Rogue: Dodge, Magus: Shield, Cleric: Warding Prayer). */
	TArray<ESimReaction> Reactions;
	/**
	 * Basic actions every member of the class can take on its turn: cards from cards.json ("pool": "basic")
	 * that never sit in the deck or hand (Magus: Arcane Ward, Focus). See SimCards::CanUseBasicAction.
	 */
	TArray<FName> BasicActions;
	/**
	 * The class's 25 numbered Common cards, slot 1 first ("baseDeck"). Heroes of the class with no "deck" of
	 * their own start from it, with their subclass's alternates swapped in (FSimUnitTemplate::DeckSwaps).
	 */
	TArray<FName> BaseDeck;
};

struct ADVENTURINGSIM_API FSimRaceDef
{
	FName Id;
	FString Name;
	ESimSize Size = ESimSize::Medium;
	/** Metres a turn. */
	double Speed = 9.0;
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
	/** The ranged loadout ("ranged"): a bow, crossbow or thrown weapon, carried beside the melee weapons. */
	FName Ranged;
	/** Fights with the ranged loadout by default ("preferRanged": the Marksman). */
	bool bPreferRanged = false;
	FName Armor;

	/** Optional hand-tuned overrides, mostly for monsters. */
	TOptional<int32> MaxHPOverride;
	TOptional<int32> ArmorOverride;
	TOptional<int32> EvasionOverride;
	TOptional<int32> AccuracyOverride;
	TOptional<double> SpeedOverride;

	/** Archetype / role / creature tags, e.g. "Archetype.Guardian", "Creature.Goblinoid". */
	TArray<FName> Tags;

	/** Combat deck: card ids, one copy each (singleton rule). Empty for a hero = the class's BaseDeck. */
	TArray<FName> Deck;
	/**
	 * Alternates swapped into the class base deck, each into the slot of its own number ("deckSwaps"). A slot
	 * mutation, "card@N", puts a card into slot N instead, so a deck can hold two similar cards, or two copies
	 * of one card (SimDeck::ParseSwap).
	 */
	TArray<FName> DeckSwaps;
	/** Fixed tiers for deck cards, card id to tier 1-3 ("deckTiers": { "sunder": "Rare" }), ahead of any creation roll. */
	TMap<FName, int32> DeckTiers;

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
	/**
	 * Where the unit stands, in metres from the map's top-left corner. Written in scenarios.json as "pos": [x, y] in
	 * metres, or as "at": [column, row] of the character map (the middle of that 1.5 m square, row 0 the top line).
	 */
	FSimPos Position;
	TOptional<int32> Level;
};

struct ADVENTURINGSIM_API FSimScenarioDef
{
	FName Id;
	FString Name;
	/** Character map, one string per row, one character per 1.5 m. See FSimGrid::FromAscii for the legend. */
	TArray<FString> MapRows;
	TArray<FSimPlacementDef> Placements;
	/** Draw rhythm: everyone draws 1 combat card every this many rounds (Cold makes it 4). */
	int32 DrawInterval = 2;
	/** Encounter difficulty, for the harness's targets (design doc, Metrics): Standard, Elite or Boss. */
	ESimTier Encounter = ESimTier::Standard;
};

namespace SimDeck
{
	/**
	 * A deckSwaps entry: "shield_bash" goes to its own number's slot (OutSlot 0); "shield_bash@4" is a slot
	 * mutation into slot 4. False if the "@N" part isn't a number.
	 */
	ADVENTURINGSIM_API bool ParseSwap(FName Entry, FName& OutCardId, int32& OutSlot);
}

/** One hand-written Rare option of a card ("rares" in cards.json): the whole card as that Rare plays. */
struct ADVENTURINGSIM_API FSimAuthoredTier
{
	/** The Rare's name, put in front of the card's ("Splitting"); for the Legendary, the new card's own name ("Arcane Barrage"). */
	FString Name;
	/** The tier line the card shows for it. */
	FString Text;
	FString Flavor;
	/** A shared Rare's family (rares.json "family": bleed, momentum ...); empty for a card's own Rares and Legendaries. */
	FString Family;
	/** A shared Rare (rares.json) this card fits, not one written for it. */
	bool bShared = false;
	FSimCardDef Card;
};

/**
 * A card's own Rare options and Legendary (deck rework, Sam 2026-12-02: Uncommon is numbers, Rare a new mechanic,
 * Legendary a transformation). SimCardGen rolls among these instead of the shared pools when a card has them.
 */
struct ADVENTURINGSIM_API FSimAuthoredRarity
{
	/** The card's own Rares first (OwnRares of them), then every shared Rare that fits it (rares.json, Sam 2026-12-03). */
	TArray<FSimAuthoredTier> Rares;
	int32 OwnRares = 0;
	/**
	 * Every Legendary built on every Rare (the Legendary keeps the Rare it grew from), or on the Common when there are no
	 * Rares: Legendary k on Rare r is Legendaries[k * Bases + r] (Bases = max(1, Rares.Num())). Empty: no Legendary.
	 */
	TArray<FSimAuthoredTier> Legendaries;
	/** How many distinct Legendaries the card has ("legendaries", Sam 2026-12-02: 3 per card for collecting). */
	int32 LegendaryKinds = 0;

	int32 Bases() const { return FMath::Max(1, Rares.Num()); }
	/** Legendary Kind built on Rare RareIndex (or on the Common), or nullptr. */
	const FSimAuthoredTier* Legendary(int32 Kind, int32 RareIndex) const
	{
		const int32 Index = Kind * Bases() + FMath::Clamp(RareIndex, 0, Bases() - 1);
		return Legendaries.IsValidIndex(Index) ? &Legendaries[Index] : nullptr;
	}
};

/**
 * Which cards a shared Rare fits (rares.json "fits", Sam 2026-12-03: an extra projectile fits shots, throws and bolts,
 * never a swing). Every field set must hold; empty lists and unset fields match anything. SimRarePool reads cards.
 */
struct ADVENTURINGSIM_API FSimRareFit
{
	/** melee, ranged, weapon (a weapon attack that takes either loadout), spell, none (SimRarePool::CardMode). */
	TArray<FName> Modes;
	TArray<ESimDeliveryKind> Deliveries;
	/** Any of: damage, heal, guard, buff, control, move, zone, draw (SimRarePool::CardRoles). */
	TArray<FName> Roles;
	TArray<ESimCardTarget> Targets;
	/** single or area; None matches both. */
	FName Shape;
	/** Needs an Attack effect; needs a weapon Attack (not a spell); only cards that deal no damage. */
	bool bAttack = false;
	bool bWeaponAttack = false;
	bool bNoDamage = false;
	int32 MinCost = 0;
	/** The card must require one of these weapon tags. */
	ESimWeaponTags Requires = ESimWeaponTags::None;
	/** Cards that already have one of these effect types are skipped. */
	TArray<ESimEffectType> NotEffects;
	/** Only these slots; never these slots. */
	TArray<ESimCardSlot> Slots;
	TArray<ESimCardSlot> NotSlots;
};

/** One shared Rare modifier (rares.json "sharedRares"): it joins the Rare options of every card it fits. */
struct ADVENTURINGSIM_API FSimSharedRare
{
	FString Name;
	FString Family;
	FString Text;
	/** It fits a card when any of these does. */
	TArray<FSimRareFit> Fits;
	/** What its patch does that a card may already have: statuses it applies, attack riders it sets, an echo. */
	TArray<ESimStatus> AddsStatuses;
	TArray<FName> AttackRiders;
	bool bEcho = false;
	/** The entry as written (condensed JSON), read again as each fitting card's Rare. */
	FString EntryJson;
};

/** Everything loaded from SimData. Lookups return nullptr when an id is unknown. */
struct ADVENTURINGSIM_API FSimContent
{
	/** Cards' own Rare and Legendary options ("rares", "legendary"), by base card id. */
	TMap<FName, FSimAuthoredRarity> AuthoredRarity;
	/** Shared Rare modifiers (rares.json), in file order. Loaded before cards.json so each card picks up the ones it fits. */
	TArray<FSimSharedRare> SharedRares;
	TMap<FName, FSimWeaponDef> Weapons;
	TMap<FName, FSimArmorDef> Armors;
	TMap<FName, FSimClassDef> Classes;
	TMap<FName, FSimRaceDef> Races;
	TMap<FName, FSimUnitTemplate> Units;
	TMap<FName, FSimScenarioDef> Scenarios;
	TMap<FName, FSimCardDef> Cards;
	/** Generated card instances built so far (SimCardGen), by instance id. Not authored content: FindCard fills it. */
	mutable TMap<FName, TSharedPtr<FSimCardDef>> GeneratedCards;

	const FSimWeaponDef* FindWeapon(FName Id) const { return Weapons.Find(Id); }
	const FSimArmorDef* FindArmor(FName Id) const { return Armors.Find(Id); }
	const FSimClassDef* FindClass(FName Id) const { return Classes.Find(Id); }
	const FSimRaceDef* FindRace(FName Id) const { return Races.Find(Id); }
	const FSimUnitTemplate* FindUnit(FName Id) const { return Units.Find(Id); }
	const FSimScenarioDef* FindScenario(FName Id) const { return Scenarios.Find(Id); }
	/**
	 * A card by id. A generated instance ("base~tier.quality.seed", SimCardGen) is built the first time it is asked
	 * for and kept in GeneratedCards, so its pointer stays valid.
	 */
	const FSimCardDef* FindCard(FName Id) const;
	/** The hand-written card for BaseId at exactly Tier (VariantOf == BaseId), or nullptr. */
	const FSimCardDef* FindVariant(FName BaseId, int32 Tier) const;

	void Reset();
};
