// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimCombatTypes.h"
#include "SimGrid.h"
#include "SimRng.h"
#include "SimUnit.h"

/**
 * A temporary terrain change from a card (CreateTerrain): the shapes it added to the field all carry Tag, and go when
 * it expires.
 */
struct ADVENTURINGSIM_API FSimTerrainChange
{
	int32 Tag = 0;
	ESimTerrain Terrain = ESimTerrain::Open;
	FSimPos Center;
	double Radius = 0.0;
	/** Goes at the start of this round. */
	int32 ExpiresRound = 0;
};

/**
 * A lingering zone (Phase A, Sam 2026-12-03; CreateZone and Summon): Spec's effects on whoever it affects that starts a
 * turn inside it, until ExpiresRound. A zone anchored on a unit (a totem's aura, a turret's reach) moves with it and ends
 * when it falls.
 */
struct ADVENTURINGSIM_API FSimZone
{
	int32 Id = 0;
	int32 OwnerId = INDEX_NONE;
	ESimTeam Team = ESimTeam::Party;
	FName CardId;
	FSimPos Center;
	int32 AnchorId = INDEX_NONE;
	FSimZoneSpec Spec;
	ESimDamageKind Kind = ESimDamageKind::Weapon;
	/** Goes at the start of this round. */
	int32 ExpiresRound = 0;
};

/**
 * The whole fight as a copyable value. Copies are cheap enough for AI
 * lookahead, and a fight replays exactly from its starting state plus the
 * command log.
 */
struct ADVENTURINGSIM_API FSimState
{
	FSimGrid Grid;
	TArray<FSimUnit> Units;
	int32 Round = 0;

	/** RNG stream ids. Each system draws from its own stream so they never shift each other. */
	static constexpr uint64 CombatStream = 1;
	static constexpr uint64 CardStream = 2;

	FSimRng CombatRng;
	/** Shuffles and draws only, so card changes never shift combat rolls. */
	FSimRng CardRng;
	uint64 Seed = 0;

	// ---- Turn order (owned by SimCombat) ----

	/** Unit ids, highest initiative first. Fixed for the whole fight. */
	TArray<int32> InitiativeOrder;
	/** The current turn group: InitiativeOrder indices [GroupStart, GroupEnd). */
	int32 GroupStart = 0;
	int32 GroupEnd = 0;
	bool bCombatStarted = false;
	bool bCombatOver = false;
	ESimTeam Winner = ESimTeam::Neutral;

	// ---- Draw rhythm (design doc, Draw rhythm) ----
	int32 OpeningHandSize = 3;
	/** Everyone draws 1 card at the start of round 1 + N, 1 + 2N, ... */
	int32 DrawInterval = 2;
	/** Draws past this are discarded. */
	int32 MaxHandSize = 7;

	TArray<FSimTerrainChange> TerrainChanges;
	/** The tag the next CreateTerrain gives its shapes (never 0, which is the map's own terrain). */
	int32 NextTerrainTag = 1;
	/** Lingering zones (Phase A). */
	TArray<FSimZone> Zones;
	int32 NextZoneId = 1;
	/** Echo (Phase A): while a card echoes, its damage, healing and Guard at this percent (SimCards::Resolve). */
	int32 ResolvePercent = 100;
	/** What the last DealDamage carried past a killing blow (0 when it didn't drop anyone). Read it straight after the call. */
	int32 LastOverkill = 0;

	/** This round's committed enemy intents, one per enemy (owned by SimIntents). */
	TArray<FSimIntent> Intents;

	FSimIntent* FindIntent(int32 UnitId);
	const FSimIntent* FindIntent(int32 UnitId) const;

	/** The running command's FSimCommand::Empower, until a path bonus spends it (Overchannel, Righteous Smite). */
	int32 PendingEmpower = 0;
	/** The running PlayCard command's FSimCommand::TargetIds (a card's picks), for SimCards::Resolve. */
	TArray<int32> PendingPicks;

	// ---- Decision stack (transient, only meaningful inside SimCombat::ApplyCommandEx) ----
	TArray<int32> ReactionAnswers;
	int32 ReactionCursor = 0;
	bool bAwaitingDecision = false;
	FSimDecision OpenDecision;

	/**
	 * Places a unit on the battlefield and assigns its id.
	 * @return the new unit's id, or INDEX_NONE with OutError set if the spot is out of bounds, blocked or overlaps a unit.
	 */
	int32 AddUnit(const FSimUnit& Unit, FString& OutError);

	FSimUnit* FindUnit(int32 UnitId);
	const FSimUnit* FindUnit(int32 UnitId) const;

	/** The living unit whose footprint covers a point, if any. */
	const FSimUnit* FindUnitAt(const FSimPos& Point) const;

	bool IsOccupied(const FSimPos& Point) const { return FindUnitAt(Point) != nullptr; }

	/** Living units of Team, illusions not counted. */
	int32 CountLiving(ESimTeam Team) const;

	void SeedRng(uint64 InSeed);

private:
	int32 NextUnitId = 1;
};

struct FSimContent;

/** Builds a starting FSimState from a scenario in SimData. */
struct ADVENTURINGSIM_API FSimScenarioBuilder
{
	/** RNG stream for loosening the starting lineup (never shifts combat or card rolls). */
	static constexpr uint64 LineupStream = 3;
	/** How far, at most, a unit starts from its written spot, in metres. */
	static constexpr double LineupJitter = 0.3;
	/** A loosened spot keeps at least this much air between two bodies; otherwise the unit keeps its written spot. */
	static constexpr double LineupGap = 0.1;

	static bool Build(const FSimContent& Content, FName ScenarioId, uint64 Seed, FSimState& OutState, TArray<FString>& OutErrors);

	/**
	 * Same, with the party swapped out: PartyOverride[i] takes the i-th party placement (its spot and
	 * level), and party placements past the end of the list are left empty. An empty list keeps the
	 * scenario's own party. More heroes than party placements get spots generated next to the
	 * scenario's own (AddPartySpots); it is an error only when no free ground is left.
	 */
	static bool Build(const FSimContent& Content, FName ScenarioId, uint64 Seed, const TArray<FName>& PartyOverride,
		FSimState& OutState, TArray<FString>& OutErrors);

	/**
	 * Adds party placements until there are WantedSpots of them: each new one copies an existing party
	 * placement (its level) onto clear ground a body's width plus a pace from it (bodies of Radius), behind the line
	 * first. New spots go right after the last party placement, so the scenario's own spots keep their order. False if
	 * the map runs out.
	 */
	static bool AddPartySpots(const FSimGrid& Grid, int32 WantedSpots, double Radius, TArray<struct FSimPlacementDef>& InOutPlacements);
};
