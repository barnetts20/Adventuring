// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimCombatTypes.h"
#include "SimGrid.h"
#include "SimRng.h"
#include "SimUnit.h"

/** A temporary terrain change from a card (CreateTerrain). The original tile comes back when it expires. */
struct ADVENTURINGSIM_API FSimTerrainChange
{
	FIntPoint Tile = FIntPoint::ZeroValue;
	ESimTileType Original = ESimTileType::Open;
	/** Reverts at the start of this round. */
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
	int32 DrawInterval = 3;
	/** Draws past this are discarded. */
	int32 MaxHandSize = 7;

	TArray<FSimTerrainChange> TerrainChanges;

	/** This round's committed enemy intents, one per enemy (owned by SimIntents). */
	TArray<FSimIntent> Intents;

	FSimIntent* FindIntent(int32 UnitId);
	const FSimIntent* FindIntent(int32 UnitId) const;

	// ---- Decision stack (transient, only meaningful inside SimCombat::ApplyCommandEx) ----
	TArray<int32> ReactionAnswers;
	int32 ReactionCursor = 0;
	bool bAwaitingDecision = false;
	FSimDecision OpenDecision;

	/**
	 * Places a unit on the grid and assigns its id.
	 * @return the new unit's id, or INDEX_NONE with OutError set if the tile is out of bounds, blocked or taken.
	 */
	int32 AddUnit(const FSimUnit& Unit, FString& OutError);

	FSimUnit* FindUnit(int32 UnitId);
	const FSimUnit* FindUnit(int32 UnitId) const;

	/** The living unit standing on a tile, if any. */
	const FSimUnit* FindUnitAt(const FIntPoint& Point) const;

	bool IsOccupied(const FIntPoint& Point) const { return FindUnitAt(Point) != nullptr; }

	int32 CountLiving(ESimTeam Team) const;

	void SeedRng(uint64 InSeed);

private:
	int32 NextUnitId = 1;
};

struct FSimContent;

/** Builds a starting FSimState from a scenario in SimData. */
struct ADVENTURINGSIM_API FSimScenarioBuilder
{
	static bool Build(const FSimContent& Content, FName ScenarioId, uint64 Seed, FSimState& OutState, TArray<FString>& OutErrors);
};
