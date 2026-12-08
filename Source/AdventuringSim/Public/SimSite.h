// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimCampaign.h"
#include "SimChecks.h"
#include "SimRng.h"

struct FSimContent;
class ISimController;

/**
 * Explorable sites (overworld design doc, build step 3): a seeded room graph with a main path from the entrance
 * to the boss, side branches, locked doors, one lock-and-key pair, and rooms that each hold a fight, a chest, a
 * trap, an event, a rest spot or nothing. SimSite::Generate builds one from a template in SimData/sites.json;
 * SimSite::Run plays a party through it with the campaign rules (HP, injuries, exhaustion, rests, prayers) and the
 * check rules (SimChecks), so a site is a playable day.
 *
 * Rooms are abstract for now: fights use the existing scenario maps, and the preview lays the graph out on a coarse
 * grid. Stitching hand-made ASCII room chunks into one tile map is the next layer. Every number is a placeholder.
 */

enum class ESimRoomRole : uint8
{
	Entrance,
	Fight,
	Elite,
	Treasure,
	Trap,
	Event,
	Rest,
	Empty,
	Boss,

	Count
};

enum class ESimSiteEvent : uint8
{
	None,
	Captive,  // Social: a prisoner or a scout talks (loot), or shouts (noise)
	Shrine,   // Lore: a blessing (party heal) or a curse (damage)
	Chasm,    // Obstacle, group: cross together or everyone gets hurt
	Tracks,   // Survival: read the signs and get the drop on the next fight

	Count
};

namespace SimSite
{
	ADVENTURINGSIM_API const TCHAR* ToString(ESimRoomRole Role);
	/** One character per role for the preview: E F X T ^ ? R . B. */
	ADVENTURINGSIM_API TCHAR Glyph(ESimRoomRole Role);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimSiteEvent Event);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimRoomRole& OutRole);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimSiteEvent& OutEvent);
}

/** The encounters a template uses at one party level. */
struct ADVENTURINGSIM_API FSimSiteLevelPool
{
	TArray<FName> Fights;
	TArray<FName> Elites;
	FName Boss;
};

struct ADVENTURINGSIM_API FSimSiteTemplate
{
	FName Id;
	FString Name;

	/** Rooms between the entrance and the boss room. */
	int32 MainMin = 4;
	int32 MainMax = 6;
	int32 BranchMin = 1;
	int32 BranchMax = 3;
	int32 BranchLengthMin = 1;
	int32 BranchLengthMax = 2;

	/** Weights for the rooms that aren't the entrance or the boss. */
	TArray<TPair<ESimRoomRole, int32>> RoleWeights;
	/** Fight and Elite rooms together, boss not counted. */
	int32 MinFights = 2;
	int32 MaxFights = 4;
	int32 MaxElites = 1;
	int32 MaxRests = 1;

	/** Party level to encounters. Generate uses the highest pool at or below the requested level. */
	TMap<int32, FSimSiteLevelPool> Pools;

	/** Doors that aren't the lock-and-key door: chance of a lock. */
	int32 LockedDoorPercent = 20;
	bool bLockAndKey = true;
	/** DCs at level 1; every DC adds (level - 1) / 2. */
	int32 DCEasy = 12;
	int32 DCMedium = 15;
	int32 DCHard = 18;
	/** Trap damage at level 1: this many d6, plus one d6 every two levels after. */
	int32 TrapDice = 2;
	int32 ChestLockedPercent = 50;
	int32 ChestTrappedPercent = 25;
	/** Treasure and Empty rooms: chance of a hidden cache. */
	int32 CachePercent = 30;
	/** Noisy actions: chance each draws a wandering fight. */
	int32 WanderPercent = 35;
	TArray<ESimSiteEvent> Events;
};

/**
 * Numeric tuning for one encounter (sites.json "encounters", balance sweep 2026-11-29): its enemies' max HP percent,
 * multiplied into the campaign's EnemyHPPercent, and to-hit and flat damage added to every enemy in it.
 */
struct ADVENTURINGSIM_API FSimEncounterTuning
{
	int32 HPPercent = 100;
	int32 Accuracy = 0;
	int32 Damage = 0;
	/** The party can talk its way past this encounter (bandits, goblins, orcs). False for the mindless dead. sites.json "parley". */
	bool bParley = true;
};

/**
 * Party-size scaling for campaign encounters (sites.json "partyScaling"), on top of FSimCampaignRules::PartySize's
 * enemy counts. Fills in the matching FSimCampaignRules fields where the rules leave them empty, so a sweep flag
 * still overrides the data.
 */
struct ADVENTURINGSIM_API FSimPartyScaling
{
	/** Index = party size; 0 or missing = 100. */
	TArray<int32> RegularHPPercentBySize;
	TArray<int32> LeaderHPPercentBySize;
	/** To-hit and flat damage added by party size (missing = 0). */
	TArray<int32> RegularAccuracyBySize;
	TArray<int32> RegularDamageBySize;
	TArray<int32> LeaderAccuracyBySize;
	TArray<int32> LeaderDamageBySize;
	bool bExactEnemyBudget = false;

	bool IsSet() const
	{
		return RegularHPPercentBySize.Num() > 0 || LeaderHPPercentBySize.Num() > 0 || RegularAccuracyBySize.Num() > 0 || RegularDamageBySize.Num() > 0
			|| LeaderAccuracyBySize.Num() > 0 || LeaderDamageBySize.Num() > 0 || bExactEnemyBudget;
	}
	void FillIn(FSimCampaignRules& Rules) const;
};

struct ADVENTURINGSIM_API FSimSiteTemplates
{
	TMap<FName, FSimSiteTemplate> Templates;
	/** Scenario id to its tuning; scenarios not listed play as built. */
	TMap<FName, FSimEncounterTuning> Encounters;
	/** Party scaling by level (sites.json "partyScaling" "levels"); key 0 holds the tables given outside "levels". */
	TMap<int32, FSimPartyScaling> PartyScaling;

	/** The party scaling for Level: the highest level key at or below it, else key 0, else none. */
	FSimPartyScaling ScalingFor(int32 Level) const;
	/** Base with Level's party scaling and Scenario's tuning applied. */
	FSimCampaignRules TunedRules(FName Scenario, const FSimCampaignRules& Base, int32 Level = 1) const;

	const FSimSiteTemplate* Find(FName Id) const { return Templates.Find(Id); }
	static bool LoadFromString(const FString& JsonText, FSimSiteTemplates& Out, TArray<FString>& OutErrors);
	static bool LoadFromDirectory(const FString& Directory, FSimSiteTemplates& Out, TArray<FString>& OutErrors);
	/** Every scenario a pool names exists and is the right kind of encounter. */
	bool Validate(const FSimContent& Content, TArray<FString>& OutErrors) const;
};

struct ADVENTURINGSIM_API FSimSiteRoom
{
	int32 Index = 0;
	ESimRoomRole Role = ESimRoomRole::Empty;
	/** Room it is entered from (INDEX_NONE for the entrance). */
	int32 Parent = INDEX_NONE;
	/** Rooms from the entrance. */
	int32 Depth = 0;
	bool bMainPath = false;
	/** Branch number, or INDEX_NONE on the main path. */
	int32 Branch = INDEX_NONE;

	/** Door from the parent: 0 = open, else the lock's DC. */
	int32 DoorDC = 0;
	/** This door opens with the site's key (or a hard lock check). */
	bool bKeyDoor = false;
	/** The key lies here. */
	bool bHoldsKey = false;

	/** Fight, Elite and Boss rooms. */
	FName Scenario;
	/** Treasure rooms: the chest. */
	int32 ChestLockDC = 0;
	int32 ChestTrapDC = 0;
	/** Treasure and Empty rooms: a hidden cache and the DC to find it. */
	int32 CacheDC = 0;
	/** Trap rooms (and trapped chests): spot DC, disarm DC, damage dice (d6). */
	int32 TrapSpotDC = 0;
	int32 TrapDisarmDC = 0;
	int32 TrapDamageDice = 0;
	ESimSiteEvent Event = ESimSiteEvent::None;
	int32 EventDC = 0;

	/** Preview layout cell. */
	FIntPoint Cell = FIntPoint::ZeroValue;
	bool bPlaced = false;
};

struct ADVENTURINGSIM_API FSimSite
{
	FName Template;
	int32 Level = 1;
	uint64 Seed = 0;
	/** Generation attempts it took to pass validation. */
	int32 Attempts = 0;
	TArray<FSimSiteRoom> Rooms;
	int32 BossRoom = INDEX_NONE;

	/** Children of a room, in index order. */
	TArray<int32> Children(int32 Room) const;
	int32 CountRole(ESimRoomRole Role) const;
};

namespace SimSite
{
	/**
	 * Builds a site from a template at a party level. Rerolls (seed + attempt) until it validates: the boss is on the
	 * main path, the key's branch joins the main path before its door, fight counts are in range, every scenario exists.
	 * False with errors if 32 attempts all fail.
	 */
	ADVENTURINGSIM_API bool Generate(const FSimContent& Content, const FSimSiteTemplate& Template, int32 Level, uint64 Seed,
		FSimSite& OutSite, TArray<FString>& OutErrors);

	/** Validation alone, for tests and for Generate. */
	ADVENTURINGSIM_API bool Validate(const FSimContent& Content, const FSimSiteTemplate& Template, const FSimSite& Site, TArray<FString>& OutErrors);

	/** Text preview: a grid map of the rooms and doors, then one line per room. */
	ADVENTURINGSIM_API FString Preview(const FSimSite& Site);
}

enum class ESimSiteOutcome : uint8
{
	Cleared,   // the boss is beaten
	Retreated, // the party left, worn down
	Wiped,     // the party died
	Blocked,   // a door on the main path wouldn't open
};

struct ADVENTURINGSIM_API FSimSiteRunOptions
{
	FSimCampaignRules Rules;
	FSimCheckPolicy Policy;
	/** Explore an optional branch only at or above this percent of party HP (a branch holding the key is always explored). */
	int32 ExploreAbovePercent = 60;
	/** Leave the site before a room when party HP is below this and no short rest is left. */
	int32 RetreatBelowPercent = 35;
	/** Short rest after a fight when party HP is below this percent, or any hero below half. */
	int32 RestBelowPercent = 75;
	/** Sneak past ordinary fights on a successful group Stealth check. */
	bool bSneak = true;
	/**
	 * Before the boss room: rest first if party HP is below this percent and a short rest is left, then turn back if
	 * it is still below and the party has somewhere to come back from (an expedition). 0 = walk in regardless.
	 */
	int32 BossReadyPercent = 0;
	/**
	 * Player-like play (2026-11-29, Sam: "it's a full fledged rpg, not a battle gauntlet"). All off by default.
	 * RestExhaustedPerHero: short rest after a fight also when the party averages this many exhausted cards per hero (0 = off).
	 * bParley: an ordinary fight the party didn't sneak past can be talked down (Social check, medium DC); an elite talked to
	 *   sends some of its guards off (one regular enemy fewer). Not bosses, not encounters with "parley": false.
	 * bPrepare: before an elite or boss, scout and prepare (Survival / Investigation / Sleight of Hand, medium DC, utility cards
	 *   help): on a pass the party gets the drop and enemies start at PrepareHPPercent of their HP (traps, sabotage, a softened door).
	 * CampsPerSite: when the party would turn back (hurt, short rests spent, or not fit for the boss), it may make camp inside the
	 *   site instead: a long rest that costs a day and keeps the site's progress. CampAmbushPercent: a wandering fight first.
	 */
	int32 RestExhaustedPerHero = 0;
	bool bParley = false;
	bool bPrepare = false;
	int32 PrepareHPPercent = 80;
	int32 CampsPerSite = 0;
	int32 CampAmbushPercent = 20;
	/**
	 * Adventuring-day cadence (Sam, 2026-11-29: "6 battles or so between long rest", 10-12 for a stress scenario): the party
	 * makes camp once this many fights have passed since the last long rest, wherever it stands (CampAmbushPercent applies).
	 * In an expedition it also stops the automatic camp between sites: the day runs on into the next site. 0 = off.
	 */
	int32 LongRestAfterFights = 0;
	int32 MaxRounds = 30;
	/** Per-encounter tuning and party scaling (FSimSiteTemplates). RunBatch and RunExpedition fill them from the templates when empty. */
	TMap<FName, FSimEncounterTuning> Encounters;
	FSimPartyScaling PartyScaling;
};

struct ADVENTURINGSIM_API FSimSiteRunResult
{
	ESimSiteOutcome Outcome = ESimSiteOutcome::Retreated;
	int32 RoomsTotal = 0;
	int32 RoomsVisited = 0;
	int32 Fights = 0;
	int32 FightsWon = 0;
	int32 Sneaked = 0;
	/** Ordinary fights talked down (bParley), elites talked thinner, elite/boss fights prepared for (bPrepare), camps inside the site. */
	int32 Parleyed = 0;
	int32 ElitesThinned = 0;
	int32 Prepared = 0;
	int32 Camps = 0;
	/**
	 * Card attrition (Sam, 2026-11-29: a normal day should get through its cards mostly fine; a gauntlet should leave some
	 * heroes struggling). Hero-days ended at a camp in this site, the exhausted share of their decks summed (percent), and
	 * those ending with half the deck or more exhausted. Fights where a hero went in with under half the deck.
	 */
	int32 DayEndHeroes = 0;
	double DayEndExhaustedPercent = 0.0;
	int32 DayEndStruggling = 0;
	int32 FightsLowDeck = 0;
	int32 Wandering = 0;
	bool bBossBeaten = false;
	/** Fights and wins by the room they happened in (Entrance stands for wandering fights). */
	int32 FightsByRole[static_cast<int32>(ESimRoomRole::Count)] = {};
	int32 WinsByRole[static_cast<int32>(ESimRoomRole::Count)] = {};
	/** Wiped runs: the kind of fight that ended them. */
	ESimRoomRole EndRole = ESimRoomRole::Count;

	int32 CheckAttempts[static_cast<int32>(ESimCheckKind::Count)] = {};
	int32 CheckPasses[static_cast<int32>(ESimCheckKind::Count)] = {};
	TMap<FName, int32> CardsPlayed;
	int32 UtilityCardsPlayed = 0;

	int32 Chests = 0;
	int32 ChestsOpened = 0;
	int32 Caches = 0;
	int32 CachesFound = 0;
	int32 FightLoot = 0;
	int32 EventLoot = 0;
	int32 Traps = 0;
	int32 TrapsSprung = 0;
	int32 TrapDamage = 0;
	int32 EventsPassed = 0;
	int32 EventsFailed = 0;
	int32 LockedDoors = 0;
	int32 DoorsOpened = 0;

	int32 ShortRests = 0;
	int32 Downs = 0;
	int32 Deaths = 0;
	int32 InjuriesEnd = 0;
	int32 CardsExhausted = 0;
	double HPEndPercent = 0.0;
	TArray<FString> Errors;
};

/**
 * An expedition (balance sweep, 2026-11-29): one party plays a chain of generated sites, camping between them, until it
 * clears them all, wipes or runs out of days. Stands in for an act of the campaign until the region map lands: deaths
 * stick (no town to hire from), a camp is a long rest with supplies, and a site the party turned back from or couldn't
 * get into is played again the next day as a new layout.
 */
struct ADVENTURINGSIM_API FSimExpeditionOptions
{
	TArray<FName> Templates;
	int32 Level = 1;
	int32 Sites = 8;
	/** Days allowed: one per site attempt. */
	int32 MaxDays = 12;
	/** At each camp, a dead hero is replaced by a fresh one of the same subclass (hiring in town, cost not modelled yet). */
	bool bRecruitAtCamp = false;
	FSimSiteRunOptions Run;
};

struct ADVENTURINGSIM_API FSimExpeditionResult
{
	bool bSurvived = false;
	bool bWiped = false;
	bool bOutOfDays = false;
	int32 SitesCleared = 0;
	int32 Days = 0;
	int32 Retreats = 0;
	int32 Blocked = 0;
	/** Every hero who died, the final wipe included. */
	int32 HeroesLost = 0;
	/** Heroes who died in a site the party came out of (not in the final wipe). */
	int32 DeathsOutsideWipe = 0;
	/** Fresh heroes hired at camp to replace the dead (bRecruitAtCamp). */
	int32 Recruits = 0;
	/** The site number (from 1) the party wiped in, 0 if it didn't. */
	int32 WipedAtSite = 0;
	/** Fights fought (wandering included) and won, fights avoided (sneaked past or talked down), short rests, camps inside sites. */
	int32 Fights = 0;
	int32 FightsWon = 0;
	int32 Avoided = 0;
	int32 ShortRests = 0;
	int32 SiteCamps = 0;
	/** Long rests taken: camps between sites and inside them. With a day cadence, Days counts these instead of site attempts. */
	int32 LongRests = 0;
	/** Card attrition over the expedition (see FSimSiteRunResult): hero-days, their exhausted share summed, those at half or worse. */
	int32 DayEndHeroes = 0;
	double DayEndExhaustedPercent = 0.0;
	int32 DayEndStruggling = 0;
	int32 FightsLowDeck = 0;
	TArray<FString> Errors;
};

namespace SimSite
{
	/** Plays a fresh party through a site in one day. */
	ADVENTURINGSIM_API FSimSiteRunResult Run(const FSimContent& Content, const FSimUtilityContent& Utility, const FSimSiteTemplate& Template, const FSimSite& Site,
		const TArray<FName>& PartyTemplates, const FSimSiteRunOptions& Options, uint64 Seed,
		ISimController& PartyController, ISimController& EnemyController);

	/** Base with Scaling filled in and Scenario's encounter tuning applied, if Encounters lists it. */
	ADVENTURINGSIM_API FSimCampaignRules TuneRules(const TMap<FName, FSimEncounterTuning>& Encounters, const FSimPartyScaling& Scaling, FName Scenario,
		const FSimCampaignRules& Base);

	/** Plays one party through an expedition of generated sites. */
	ADVENTURINGSIM_API FSimExpeditionResult RunExpedition(const FSimContent& Content, const FSimUtilityContent& Utility,
		const FSimSiteTemplates& Templates, const TArray<FName>& PartyTemplates, const FSimExpeditionOptions& Options, uint64 Seed,
		ISimController& PartyController, ISimController& EnemyController);

	/** Many runs of each template: a markdown report with outcome rates, check pass rates, loot, traps and card use. */
	struct ADVENTURINGSIM_API FBatchOptions
	{
		TArray<FName> Templates;
		TArray<FName> Party;
		FString PartyLabel;
		int32 Level = 1;
		int32 Runs = 200;
		uint64 Seed = 1;
		FSimSiteRunOptions Run;
	};
	ADVENTURINGSIM_API FString RunBatch(const FSimContent& Content, const FSimUtilityContent& Utility, const FSimSiteTemplates& Templates,
		const FBatchOptions& Options, ISimController& PartyController, ISimController& EnemyController, TArray<FString>& OutErrors);
}
