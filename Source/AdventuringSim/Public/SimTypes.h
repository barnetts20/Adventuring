// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "Misc/EnumClassFlags.h"

/** The six attributes. Order matters: it is the index into FSimAttributes. */
enum class ESimAttribute : uint8
{
	Might,
	Agility,
	Wits,
	Spirit,
	Presence,
	Luck,

	Count
};

enum class ESimTeam : uint8
{
	Party,
	Enemy,
	Neutral,
};

/** Enemy tiers from the design doc. Heroes have no tier; their HP comes from class. */
enum class ESimTier : uint8
{
	Minion,
	Standard,
	Elite,
	Boss,
};

enum class ESimSize : uint8
{
	Small,
	Medium,
	Large,
};

enum class ESimArmorCategory : uint8
{
	None,
	Light,
	Medium,
	Heavy,
};

/** What a grid tile is, independent of its elevation. */
enum class ESimTileType : uint8
{
	Open,
	/** Blocks movement and line of sight. */
	Wall,
	/** Blocks movement, gives half cover, does not block sight. */
	LowWall,
	/** Passable, costs double movement. */
	Difficult,
};

enum class ESimWeaponTags : uint16
{
	None      = 0,
	Light     = 1 << 0,
	Finesse   = 1 << 1,
	Heavy     = 1 << 2,
	TwoHanded = 1 << 3,
	Versatile = 1 << 4,
	Reach     = 1 << 5,
	Thrown    = 1 << 6,
	Ranged    = 1 << 7,
	Shield    = 1 << 8,
	Loading   = 1 << 9,
};
ENUM_CLASS_FLAGS(ESimWeaponTags);

/** Which turn slot a card or basic action uses (design doc, Turn structure). Move is not a card slot. */
enum class ESimCardSlot : uint8
{
	Quick,
	Primary,
	Bonus,
	/** Played on other units' turns. Reaction cards resolve once the decision stack lands (step 5). */
	Reaction,
};

/** The prototype's status set (Combat prototype, In scope). Count doubles as "no status". */
enum class ESimStatus : uint8
{
	/** Must attack the status source when it can. */
	Taunted,
	/** Attacks against anyone except the status source take an accuracy penalty. */
	Marked,
	/** Can't be targeted except from an adjacent tile; the next attack gets a bonus, then Hidden ends. */
	Hidden,
	/** Takes Magnitude damage at the start of each of its turns, ignoring Armor and Guard. */
	Poisoned,
	/** Half speed. */
	Slowed,
	/** Can't move on its own (forced movement still works). */
	Rooted,
	/** Loses its next turn and can't react. */
	Stunned,
	/** Can't play cards (basic actions still work). */
	Silenced,

	Count
};

/** Who or what a card is aimed at when played. */
enum class ESimCardTarget : uint8
{
	/** No choice: the card acts on its player (and areas around it). */
	Self,
	Enemy,
	Ally,
	AllyOrSelf,
	/** A grid tile: movement destinations and areas. */
	Tile,
};

/** How a card's range is measured. */
enum class ESimCardRange : uint8
{
	/** The equipped weapon's reach or range, with the usual sight rules. */
	Weapon,
	/** Melee reach only (1, or 2 with a Reach weapon), even when holding a bow. */
	Melee,
	/** A fixed number of tiles with line of sight. */
	Fixed,
};

/** Card effect primitives (design doc, Card schema). */
enum class ESimEffectType : uint8
{
	/** Weapon attack: to-hit roll, then [W] dice + extra dice, Armor applies. */
	Attack,
	/** Automatic damage, no to-hit roll. Armor applies. */
	Damage,
	Heal,
	Guard,
	ApplyStatus,
	RemoveStatus,
	/** The player moves to the chosen tile (walk, or jump with Jump). */
	Move,
	/** Target is pushed directly away from the player. */
	Push,
	/** Target is pulled toward the player. */
	Pull,
	Draw,
	GainResource,
	CreateTerrain,
};

/** Which units an effect lands on, relative to the card's target and player. */
enum class ESimEffectWho : uint8
{
	/** The chosen target unit. */
	Target,
	/** The card's player. */
	Self,
	/** Every enemy of the player within Radius of the target (unit or tile). */
	EnemiesNearTarget,
	/** Every enemy within Radius of the player. */
	EnemiesNearSelf,
	/** Every ally within Radius of the player, the player included. */
	AlliesNearSelf,
	/** Enemies adjacent to both the player and the target (Cleave's arc), the target included. */
	Arc,
};

/** The Condition wrapper: an effect only applies when this holds. */
enum class ESimConditionType : uint8
{
	Always,
	/** The card's attack on this target hit (for Self effects: any attack of the card hit). */
	OnHit,
	OnMiss,
	OnCrit,
	/** The attack's natural d20 was at least Value. */
	NaturalAtLeast,
	TargetHasStatus,
	TargetLacksStatus,
	/** Target is at or below half its max HP. */
	TargetBloodied,
};

/** String conversion for enums, used by the JSON loader and debug output. Parsing is case-insensitive. */
namespace SimEnums
{
	ADVENTURINGSIM_API const TCHAR* ToString(ESimAttribute Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimTeam Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimTier Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimSize Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimArmorCategory Value);
	ADVENTURINGSIM_API FString ToString(ESimWeaponTags Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimTileType Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimCardSlot Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimStatus Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimCardTarget Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimCardRange Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimEffectType Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimEffectWho Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimConditionType Value);

	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimAttribute& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimTeam& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimTier& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimSize& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimArmorCategory& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimTileType& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimCardSlot& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimStatus& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimCardTarget& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimCardRange& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimEffectType& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimEffectWho& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimConditionType& OutValue);
	/** Parses a single weapon tag name such as "Finesse" or "TwoHanded". */
	ADVENTURINGSIM_API bool ParseWeaponTag(const FString& Text, ESimWeaponTags& OutValue);
}
