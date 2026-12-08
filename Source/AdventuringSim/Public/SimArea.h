// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimCampaign.h"
#include "SimChecks.h"
#include "SimRng.h"
#include "SimWorld.h"

struct FSimContent;
struct FSimSiteTemplates;
struct FSimWorld;
struct FSimWorldKnowledge;
struct FSimWorldRules;

/**
 * Zone areas (world map build step 2, Sam 2026-11-29: "Each node generates a corresponding area when entered, with its
 * own potential enemies, npcs, connected zones and dungeons"). Entering a world zone builds its area from the zone's
 * seed: a handful of locations explored on foot (a town's square, inn, market and temple; a cemetery's graves and
 * crypt), NPCs at each, events that are checks and can turn into a fight, wandering fights in wild places, and a site
 * location that holds the zone's dungeon (a SimSite template). The area is left through its exit before the party
 * travels. A secret zone's entrance hides in one location of its host's area, found with a check.
 *
 * Rules data lives in SimData/areas.json. The AI DM reads the visit log (events passed and failed, NPCs met, secrets
 * found) to decide story beats; that hook is build step 4.
 */

enum class ESimLocationRole : uint8
{
	/** Where the party arrives and leaves: the town gate, the trailhead. */
	Exit,
	Social,
	/** An inn or fire pit: somewhere to rest. */
	Rest,
	Shop,
	Temple,
	Landmark,
	/** Out of doors and unwatched: wandering fights can find the party here. */
	Wild,
	/** Holds the zone's dungeon. */
	Site,

	Count
};

enum class ESimAreaOutcome : uint8
{
	None,
	Loot,
	/** Puts a hidden zone next to the party's map on it (SimWorld::Reveal). */
	Rumor,
	/** The party heals a little. */
	Blessing,
	Fight,
	Harm,

	Count
};

namespace SimAreaEnums
{
	ADVENTURINGSIM_API const TCHAR* ToString(ESimLocationRole Role);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimAreaOutcome Outcome);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimLocationRole& Out);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimAreaOutcome& Out);
}

struct ADVENTURINGSIM_API FSimLocationDef
{
	FName Id;
	FString Name;
	ESimLocationRole Role = ESimLocationRole::Social;
	/** Proper names, one picked per area (the Crooked Lantern); empty = Name. */
	TArray<FString> Names;
	/** Who can be met here. */
	TArray<FString> NpcRoles;
};

/** The areas of one zone kind (areas.json "areas"). */
struct ADVENTURINGSIM_API FSimAreaDef
{
	FName Kind;
	FName Exit;
	TArray<FName> Required;
	TArray<FName> Optional;
	int32 OptionalMin = 0;
	int32 OptionalMax = 0;
	/** Percent chance each location (not the exit or the site) holds an event. */
	int32 EventPercent = 30;
	/** Percent chance a wild location sends a wandering fight when the party goes there. */
	int32 WanderPercent = 0;
	/**
	 * areas.json "bySize": per zone size class, how many optional places (if given) and extra places on top (a big
	 * city's second inn and third market: the same place may come more than once).
	 */
	bool bOptionalFor[static_cast<int32>(ESimZoneSize::Count)] = {};
	FIntPoint OptionalFor[static_cast<int32>(ESimZoneSize::Count)];
	TArray<FName> ExtraFor[static_cast<int32>(ESimZoneSize::Count)];
};

struct ADVENTURINGSIM_API FSimAreaEventDef
{
	FName Id;
	FString Text;
	/** Locations it can happen at. */
	TArray<FName> Where;
	ESimCheckKind Kind = ESimCheckKind::Social;
	TArray<FName> Skills;
	/** 0 easy, 1 medium, 2 hard: the site DCs, scaled by level. */
	int32 Difficulty = 1;
	ESimAreaOutcome Pass = ESimAreaOutcome::None;
	ESimAreaOutcome Fail = ESimAreaOutcome::None;
	/** Fight on a failure: scenario family played at the area's level (family_l1, family_l5); none = the world's hostile pool. */
	FName FightFamily;
};

/** SimData/areas.json. */
struct ADVENTURINGSIM_API FSimAreaRules
{
	TArray<FSimLocationDef> Locations;
	TArray<FSimAreaDef> Areas;
	TArray<FSimAreaEventDef> Events;
	TArray<FString> NpcNames;
	int32 NpcsMin = 0;
	int32 NpcsMax = 2;
	TArray<TPair<FName, int32>> Dispositions;
	/** Event DCs at level 1 (as sites.json); each adds (level - 1) / 2. */
	int32 DCEasy = 12;
	int32 DCMedium = 15;
	int32 DCHard = 18;

	const FSimLocationDef* FindLocation(FName Id) const;
	const FSimAreaDef* FindArea(FName Kind) const;

	static bool LoadFromString(const FString& JsonText, FSimAreaRules& Out, TArray<FString>& OutErrors);
	static bool LoadFromDirectory(const FString& Directory, FSimAreaRules& Out, TArray<FString>& OutErrors);
	/**
	 * Cross-checks against the world and content: every zone kind has an area, every secret feature's location is one its
	 * host's area can hold, every area with a dungeon has a site location (and none without), every skill, event fight and
	 * dungeon template exists at the levels the world uses.
	 */
	bool Validate(const FSimWorldRules& World, const FSimContent& Content, const FSimUtilityContent& Utility, const FSimSiteTemplates& Sites,
		TArray<FString>& OutErrors) const;
};

struct ADVENTURINGSIM_API FSimAreaNpc
{
	FString Name;
	FString Role;
	FName Disposition;
};

/** A hidden entrance to a secret zone, in one location of its host's area. */
struct ADVENTURINGSIM_API FSimAreaSecret
{
	int32 Zone = INDEX_NONE;
	FString Text;
	FSimCheck Check;
};

struct ADVENTURINGSIM_API FSimAreaLocation
{
	int32 Index = 0;
	FName Id;
	FString Name;
	ESimLocationRole Role = ESimLocationRole::Social;
	TArray<FSimAreaNpc> Npcs;
	/** The event here, if any, its check and the fight a failure starts. */
	FName Event;
	FString EventText;
	FSimCheck EventCheck;
	ESimAreaOutcome Pass = ESimAreaOutcome::None;
	ESimAreaOutcome Fail = ESimAreaOutcome::None;
	FName FailScenario;
	/** Wild locations: a wandering fight met on the way in (rolled at generation, so the area is the same every time it's built). */
	FName WanderScenario;
	/** Site locations: the dungeon to generate (SimSite::Generate with this template, level and seed). */
	FName SiteTemplate;
	uint64 SiteSeed = 0;
	TArray<FSimAreaSecret> Secrets;
};

struct ADVENTURINGSIM_API FSimArea
{
	int32 Zone = INDEX_NONE;
	FName Kind;
	FString Name;
	int32 Level = 1;
	uint64 Seed = 0;
	/** Index 0 is the exit. */
	TArray<FSimAreaLocation> Locations;

	int32 Find(FName LocationId) const;
	int32 SiteLocation() const;
};

/** What happened while the party explored an area, in order. */
enum class ESimAreaStepKind : uint8
{
	Enter,
	Meet,
	EventPassed,
	EventFailed,
	Wander,
	SecretSpotted,
	SecretMissed,
	Site,
	Leave
};

struct ADVENTURINGSIM_API FSimAreaStep
{
	ESimAreaStepKind Kind = ESimAreaStepKind::Enter;
	int32 Location = INDEX_NONE;
	FString Text;
	/** The outcome that came of it (a passed or failed event). */
	ESimAreaOutcome Outcome = ESimAreaOutcome::None;
	/** A fight to play: an event gone wrong or a wandering fight. */
	FName Scenario;
	/** A zone a rumor put on the map, or a secret zone found. */
	int32 Zone = INDEX_NONE;
	/** The check result, for events and perception rolls. */
	int32 Margin = 0;
	/** Perception: who rolled (party index), the skill, the percentile roll and the DC it was against. */
	int32 Hero = INDEX_NONE;
	FName Skill;
	int32 Roll = 0;
	int32 DC = 0;
};

struct ADVENTURINGSIM_API FSimAreaVisit
{
	TArray<FSimAreaStep> Steps;
	int32 EventsPassed = 0;
	int32 EventsFailed = 0;
	/** Fights the area started (failed events and wandering fights); listed in Steps, not played here. */
	int32 Fights = 0;
	int32 Rumors = 0;
	int32 SecretsFound = 0;
	int32 SecretsMissed = 0;
	int32 Npcs = 0;
};

/** How the party explores an area in the sim. */
struct ADVENTURINGSIM_API FSimAreaExploreOptions
{
	/** Roll the party's perception for each location's hidden ways when it first gets there (SimArea::Perceive). */
	bool bPerceive = true;
	/** Leave the site location alone (the dungeon is its own run). */
	bool bSkipSite = true;
	FSimCheckPolicy Policy;
	/** For blessings and harm: max HP with injuries. */
	FSimCampaignRules Rules;
};

/** A hero's best modifier for a skill. */
struct ADVENTURINGSIM_API FSimSense
{
	/** Party index; INDEX_NONE: nobody living can roll it. */
	int32 Hero = INDEX_NONE;
	FString Name;
	int32 Modifier = 0;
};

/**
 * The party's best living hero for each skill, for checks the party doesn't choose to make (perception on entering a
 * zone): that hero rolls d20 + modifier, with no cards and no helper.
 */
struct ADVENTURINGSIM_API FSimPartySenses
{
	TMap<FName, FSimSense> Skills;

	bool IsSet() const { return Skills.Num() > 0; }
	/** The best hero for any of these skills (ties: the first skill listed). OutSkill: the skill that hero rolls. */
	FSimSense BestFor(const TArray<FName>& CheckSkills, FName& OutSkill) const;
};

namespace SimArea
{
	/**
	 * Builds the area of a world zone: its kind's locations, NPCs, events, wandering fights, dungeon and secret entrances.
	 * DangerBonus is added to the zone's danger (the campaign builds at the zone's own danger, then Rescale()s).
	 */
	ADVENTURINGSIM_API bool Generate(const FSimAreaRules& Rules, const FSimWorldRules& WorldRules, const FSimWorld& World, int32 Zone,
		FSimArea& OutArea, TArray<FString>& OutErrors, int32 DangerBonus = 0);

	/**
	 * Moves a built area to another level: its fights become the same families' scenarios at that level (every family
	 * an area can field has all of LevelByDanger's levels: the content checks say so) and its event DCs move with it.
	 * Nothing random: the same area rescaled to the same level is always the same. False if it was already there.
	 */
	ADVENTURINGSIM_API bool Rescale(const FSimAreaRules& Rules, FSimArea& Area, int32 Level);

	/** A level-suffixed scenario id ("bandit_ambush_l5") at another level ("bandit_ambush_l11"); others come back as they are. */
	ADVENTURINGSIM_API FName ScenarioAtLevel(FName Scenario, int32 Level);

	/** Text listing of an area. */
	ADVENTURINGSIM_API FString Describe(const FSimArea& Area, const FSimWorld& World);

	/**
	 * A party explores an area on foot, location by location: rolls perception for the hidden ways there, meets the NPCs,
	 * takes on each event with a check (SimChecks, utility cards included) and meets wandering fights.
	 * Rumors and spotted entrances go on the party's map. Fights are listed, not played: the caller plays them (the greybox, or a site run).
	 */
	ADVENTURINGSIM_API FSimAreaVisit Explore(const FSimAreaRules& Rules, const FSimWorld& World, FSimWorldKnowledge& Knowledge, const FSimArea& Area,
		const FSimUtilityContent& Utility, const TArray<FSimHeroSheet>& Sheets, FSimPartyState& Party, const FSimAreaExploreOptions& Options, FSimRng& Rng);

	/** Takes on a location's event with a party check (utility cards included) and applies its outcome. False if there is none. */
	ADVENTURINGSIM_API bool ResolveEvent(const FSimWorld& World, FSimWorldKnowledge& Knowledge, const FSimArea& Area, int32 Location,
		const FSimUtilityContent& Utility, const TArray<FSimHeroSheet>& Sheets, FSimPartyState& Party, const FSimAreaExploreOptions& Options,
		FSimRng& Rng, FSimAreaStep& OutStep);

	/** The party's best living hero for each skill (Sheets in party order). */
	ADVENTURINGSIM_API FSimPartySenses Senses(const FSimUtilityContent& Utility, const TArray<FSimHeroSheet>& Sheets, const FSimPartyState& Party);

	/**
	 * Perception at a location: for each hidden way there not yet on the map, the hero best at its skills rolls d20 +
	 * modifier against its DC (natural 20 spots it, natural 1 misses), with no cards; with advantage, two d20s and the
	 * higher counts (an active search). Spotted ways go on the map. One step per hidden way rolled for.
	 */
	ADVENTURINGSIM_API TArray<FSimAreaStep> Perceive(const FSimWorld& World, FSimWorldKnowledge& Knowledge, const FSimArea& Area, int32 Location,
		const FSimPartySenses& PartySenses, bool bAdvantage, FSimRng& Rng);

	/** Text log of a visit, one line per step. */
	ADVENTURINGSIM_API FString DescribeVisit(const FSimArea& Area, const FSimWorld& World, const FSimAreaVisit& Visit);
}
