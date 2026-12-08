// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimRng.h"

/**
 * The world map (overworld design doc, "World map: a graph of zones", Sam 2026-11-29): a graph of zones of interest
 * generated with the campaign. Zones sit on a 2D map joined by roads, trails and wild crossings; the party knows the
 * zones it has visited, the routes out of them and the zones at their far ends, and nothing else. Secret zones (a
 * cultist dungeon under a barn) hang off a host zone through an entrance hidden in the host's area, and appear on the
 * map once found. Travel is timed: the party token moves along a route hour by hour in daylight, camps at night, and
 * meets hostile and friendly encounters on the way.
 *
 * Rules data lives in SimData/world.json. Entering a zone generates its area with the site generator (SimSite) from
 * the zone's area template and seed; that wiring is build step 2.
 */

enum class ESimRouteKind : uint8
{
	Road,
	Trail,
	Wild,
	/** A zone's hidden entrance to its secret zone: found inside the host's area, not on the map. */
	Secret,
	/** Between a city and one of its districts: a gate walked straight through in the area, no journey. */
	Gate,
	Count
};

enum class ESimZoneKnowledge : uint8
{
	/** Not on the party's map. */
	Hidden,
	/** On the map as a name and kind (the far end of a known route, or a rumor); how it connects onward is unknown. */
	Seen,
	/** Been there: every route out of it is known. */
	Visited
};

/** How big a zone is laid out (world.json kinds weight them; buildings.json kinds give each a map size). */
enum class ESimZoneSize : uint8
{
	/** About 32 cells across. */
	Small,
	/** 64. */
	Medium,
	/** 128. */
	Large,
	/** 256: a city district. */
	Huge,
	/** A one-off, up to 512 cells across. */
	Vast,
	Count
};

namespace SimWorldEnums
{
	ADVENTURINGSIM_API const TCHAR* ToString(ESimRouteKind Kind);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimZoneKnowledge Knowledge);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimZoneSize Size);
	ADVENTURINGSIM_API bool ParseSize(const FString& Text, ESimZoneSize& Out);
}

struct ADVENTURINGSIM_API FSimWorldPoint
{
	double X = 0.0;
	double Y = 0.0;
};

/** A hidden entrance's place in its host's area and the check that finds it (any listed skill). */
struct ADVENTURINGSIM_API FSimSecretFeature
{
	FString Text;
	/** The location in the host's area (areas.json) where the entrance hides: the barn, the inn, the mausoleum. */
	FName Location;
	TArray<FName> Skills;
};

/** One kind of zone (world.json "kinds"). */
struct ADVENTURINGSIM_API FSimZoneKindDef
{
	FName Id;
	int32 Weight = 1;
	/** At most this many in a world (0 = no cap). */
	int32 Max = 0;
	bool bSettlement = false;
	/** May be the starting zone. */
	bool bStart = false;
	/** Only ever generated as a secret zone. */
	bool bSecretOnly = false;
	/** Site template (sites.json) its area is generated from; none yet for settlements, camps and shrines (build step 2). */
	FName AreaTemplate;
	TArray<FString> Names;
	/** Kinds of secret zone this kind can hide, and where in its area the entrance can be. */
	TArray<FName> Hosts;
	TArray<FSimSecretFeature> Features;
	/**
	 * world.json "districts": a city of this kind gets this many district zones round it (of DistrictKind), each joined to
	 * it by a gate route. Districts take their names from DistrictKind's names.
	 */
	FName DistrictKind;
	int32 DistrictsMin = 0;
	int32 DistrictsMax = 0;
	/** world.json "sizes": weight of each size class (by ESimZoneSize); medium only if not given. */
	int32 SizeWeights[static_cast<int32>(ESimZoneSize::Count)] = { 0, 1, 0, 0, 0 };
};

struct ADVENTURINGSIM_API FSimRouteKindDef
{
	/** Map units per hour. */
	double Speed = 20.0;
	/** Percent chance of an encounter in each hour on the route. */
	int32 EncounterPerHour = 5;
	/** Percent of those encounters that are hostile. */
	int32 HostilePercent = 50;
};

/** SimData/world.json. */
struct ADVENTURINGSIM_API FSimWorldRules
{
	int32 Zones = 20;
	int32 Secrets = 3;
	double Width = 1000.0;
	double Height = 700.0;
	double MinSpacing = 115.0;
	/** Percent of the candidate routes (a Gabriel graph of the zones) dropped, where the map stays connected without them. */
	int32 PrunePercent = 35;
	/** Travel happens in daylight: this many hours from DayStartHour, then the party camps. */
	int32 HoursPerDay = 10;
	int32 DayStartHour = 8;
	/** Percent chance a night's camp on the road is attacked. */
	int32 CampAmbushPercent = 15;
	/** Percent chance a friendly encounter shares a rumor (reveals a zone next to one the party has seen or visited). */
	int32 RumorPercent = 50;
	FSimRouteKindDef Routes[static_cast<int32>(ESimRouteKind::Count)];
	/** Danger tier by hops from the start zone (the last entry holds beyond). */
	TArray<int32> DangerByHops = { 1, 1, 2, 2, 3 };
	/** Level of a zone's fights by danger (index 0 = danger 1; the last entry holds beyond). */
	TArray<int32> LevelByDanger = { 1, 1, 5 };
	/** Campaign progress: danger added everywhere once the party reaches a level (the highest key at or below it). */
	TMap<int32, int32> DangerByPartyLevel;
	/** Danger added everywhere once the primary clock is half full or more (the doom draws near). */
	int32 DangerFromDoom = 0;
	/** The most danger a zone can have, all of it counted. */
	int32 MaxDanger = 10;
	/** Hostile encounter scenarios by danger tier. */
	TMap<int32, TArray<FName>> Hostile;
	TArray<FString> Friendly;
	TArray<FSimZoneKindDef> Kinds;

	const FSimZoneKindDef* FindKind(FName Id) const;
	int32 LevelFor(int32 Danger) const
	{
		return LevelByDanger.Num() > 0 ? LevelByDanger[FMath::Clamp(Danger - 1, 0, LevelByDanger.Num() - 1)] : 1;
	}
	/** Danger the party's level adds to every zone (DangerByPartyLevel). */
	int32 PartyDanger(int32 PartyLevel) const
	{
		int32 Best = -1;
		int32 Bonus = 0;
		for (const TPair<int32, int32>& Pair : DangerByPartyLevel)
		{
			if (Pair.Key <= PartyLevel && Pair.Key > Best)
			{
				Best = Pair.Key;
				Bonus = Pair.Value;
			}
		}
		return Bonus;
	}

	static bool LoadFromString(const FString& JsonText, FSimWorldRules& Out, TArray<FString>& OutErrors);
	static bool LoadFromDirectory(const FString& Directory, FSimWorldRules& Out, TArray<FString>& OutErrors);
};

struct ADVENTURINGSIM_API FSimWorldZone
{
	int32 Index = 0;
	FName Kind;
	FString Name;
	FSimWorldPoint Position;
	/** 1 near the start, higher further out: picks the hostile pool and the area's level band. */
	int32 Danger = 1;
	/** Seeds the zone's area when the party enters. */
	uint64 Seed = 0;
	FName AreaTemplate;
	bool bSettlement = false;
	/** A secret zone: reached only through Host's hidden entrance, on the map once discovered. */
	bool bSecret = false;
	int32 Host = INDEX_NONE;
	FSimSecretFeature Entrance;
	/** DC of the check that finds the entrance in the host's area. */
	int32 EntranceDC = 0;
	/** How big its area is laid out, rolled from its kind's sizes on its own stream (other rolls don't move). */
	ESimZoneSize Size = ESimZoneSize::Medium;
	/** A city with districts and each of its districts: the city zone's index (INDEX_NONE for everything else). */
	int32 City = INDEX_NONE;
};

struct ADVENTURINGSIM_API FSimWorldRoute
{
	int32 A = INDEX_NONE;
	int32 B = INDEX_NONE;
	ESimRouteKind Kind = ESimRouteKind::Trail;
	double Length = 0.0;
	double Hours = 0.0;
	/** For drawing: A's position, bends, B's position. */
	TArray<FSimWorldPoint> Points;

	int32 Other(int32 Zone) const { return Zone == A ? B : A; }
	bool Touches(int32 Zone) const { return Zone == A || Zone == B; }
};

struct ADVENTURINGSIM_API FSimWorld
{
	uint64 Seed = 0;
	int32 Start = 0;
	TArray<FSimWorldZone> Zones;
	TArray<FSimWorldRoute> Routes;

	/** Route indices touching Zone. */
	TArray<int32> RoutesOf(int32 Zone) const;
	/** The route between two zones, or INDEX_NONE. */
	int32 FindRoute(int32 A, int32 B) const;
	/** Secret zones whose entrance is in Host's area. */
	TArray<int32> SecretsIn(int32 Host) const;
};

/** What the party's map shows. */
struct ADVENTURINGSIM_API FSimWorldKnowledge
{
	TArray<ESimZoneKnowledge> Zones;
	TArray<bool> Routes;

	bool IsKnown(int32 Zone) const { return Zones.IsValidIndex(Zone) && Zones[Zone] != ESimZoneKnowledge::Hidden; }
	bool IsVisited(int32 Zone) const { return Zones.IsValidIndex(Zone) && Zones[Zone] == ESimZoneKnowledge::Visited; }
	bool IsRouteKnown(int32 Route) const { return Routes.IsValidIndex(Route) && Routes[Route]; }
};

struct ADVENTURINGSIM_API FSimWorldClock
{
	int32 Day = 1;
	/** Hour of the day, 0-24. */
	double Hour = 8.0;
};

enum class ESimTravelEventKind : uint8
{
	Depart,
	Hostile,
	Friendly,
	Camp,
	CampAmbush,
	Arrive
};

struct ADVENTURINGSIM_API FSimTravelEvent
{
	ESimTravelEventKind Kind = ESimTravelEventKind::Depart;
	int32 Day = 1;
	double Hour = 0.0;
	/** Zone the leg leaves from, and how far along its route (0-1) the party is: where the token stands on the map. */
	int32 From = INDEX_NONE;
	int32 Route = INDEX_NONE;
	double Along = 0.0;
	/** Hostile and camp ambush: the fight. */
	FName Scenario;
	/** Friendly: who the party met. */
	FString Text;
	/** Friendly with a rumor: the zone it put on the map (and the route to it), or INDEX_NONE. */
	int32 RevealedZone = INDEX_NONE;
};

/** A trip in progress: the zones to pass, the leg the party is on and how many hours of it are behind them. */
struct ADVENTURINGSIM_API FSimTravelPlan
{
	TArray<int32> Path;
	int32 Leg = 0;
	double LegHoursDone = 0.0;
	FString Error;

	bool IsDone() const { return Path.Num() == 0 || Leg >= Path.Num() - 1; }
};

struct ADVENTURINGSIM_API FSimTravelResult
{
	bool bArrived = false;
	/** Stopped at a fight (ContinueTravel with bStopAtHostile): the last event is the fight. */
	bool bStoppedForFight = false;
	double Hours = 0.0;
	int32 Camps = 0;
	int32 Hostile = 0;
	int32 Friendly = 0;
	TArray<FSimTravelEvent> Events;
	FString Error;
};

namespace SimWorld
{
	/** A hostile encounter for a danger tier: from that tier's pool, else the nearest lower one. None if there is none. */
	ADVENTURINGSIM_API FName PickHostile(const FSimWorldRules& Rules, int32 Danger, FSimRng& Rng);

	/** Generates the world for a campaign seed. False with errors if the rules can't place enough zones. */
	ADVENTURINGSIM_API bool Generate(const FSimWorldRules& Rules, uint64 Seed, FSimWorld& OutWorld, TArray<FString>& OutErrors);

	/** Structural checks: every surface zone reachable from the start over non-secret routes, each secret zone with a host and one secret route. */
	ADVENTURINGSIM_API bool Validate(const FSimWorld& World, TArray<FString>& OutErrors);

	/** A fresh map: everything hidden, then the start zone visited. */
	ADVENTURINGSIM_API FSimWorldKnowledge StartKnowledge(const FSimWorld& World);

	/** Arrives at a zone: it becomes visited, every route out of it known (secret ones only once their zone is discovered), their far ends seen. */
	ADVENTURINGSIM_API void Visit(const FSimWorld& World, FSimWorldKnowledge& Knowledge, int32 Zone);

	/** The party found a secret zone's entrance in its host's area: the zone and its secret route go on the map. False if it isn't secret. */
	ADVENTURINGSIM_API bool Discover(const FSimWorld& World, FSimWorldKnowledge& Knowledge, int32 SecretZone);

	/** Puts a zone and a route to it from a known zone on the map, as a rumor does. False if the zone is secret or already known. */
	ADVENTURINGSIM_API bool Reveal(const FSimWorld& World, FSimWorldKnowledge& Knowledge, int32 Zone);

	/** A rumor: puts a random hidden surface zone one route away from the party's map on it. The zone, or INDEX_NONE if none is left. */
	ADVENTURINGSIM_API int32 RevealRumor(const FSimWorld& World, FSimWorldKnowledge& Knowledge, FSimRng& Rng);

	/** Fastest path over known routes from a visited zone to a known zone (zones in order, From first), or empty. */
	ADVENTURINGSIM_API TArray<int32> FindPath(const FSimWorld& World, const FSimWorldKnowledge& Knowledge, int32 From, int32 To);

	/** Starts a trip from a visited zone to a known zone along FindPath. Plan.Path is empty (and Error set) if there is no known way. */
	ADVENTURINGSIM_API FSimTravelPlan PlanTravel(const FSimWorld& World, const FSimWorldKnowledge& Knowledge, int32 From, int32 To);

	/**
	 * Moves the party along its plan hour by hour: daylight only (a camp each night, with a chance of an ambush), an
	 * encounter roll each hour by route kind, rumors from friendly encounters, each zone on the way visited on arrival.
	 * With bStopAtHostile it returns at the first fight (ambush or hostile encounter) with the plan at the party's spot on
	 * the route, so the caller can play the fight and call it again; otherwise fights are only listed.
	 */
	ADVENTURINGSIM_API FSimTravelResult ContinueTravel(const FSimWorldRules& Rules, const FSimWorld& World, FSimWorldKnowledge& Knowledge,
		FSimWorldClock& Clock, FSimTravelPlan& Plan, FSimRng& Rng, bool bStopAtHostile = false, int32 DangerBonus = 0);

	/** PlanTravel then ContinueTravel to the end, fights listed but not stopped for. */
	ADVENTURINGSIM_API FSimTravelResult Travel(const FSimWorldRules& Rules, const FSimWorld& World, FSimWorldKnowledge& Knowledge,
		FSimWorldClock& Clock, int32 From, int32 To, FSimRng& Rng, int32 DangerBonus = 0);

	/** A text listing of the world and what the party knows. */
	ADVENTURINGSIM_API FString Describe(const FSimWorld& World, const FSimWorldKnowledge* Knowledge = nullptr);

	/** An SVG drawing of the map: only what the party knows when Knowledge is given, everything otherwise; Path in gold. */
	ADVENTURINGSIM_API FString ToSvg(const FSimWorld& World, const FSimWorldKnowledge* Knowledge = nullptr, const TArray<int32>& Path = TArray<int32>());
}
