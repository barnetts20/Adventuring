// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimGeo.h"
#include "SimGrid.h"

struct FSimState;
struct FSimUnit;

/**
 * Movement costs from one origin, for one mover (gridless, Sam 2026-12-01). The search runs over a 0.5 m lattice
 * (SimGeo::NavStep: three nodes a tile, every tile centre a node) with straight and diagonal links; each link costs
 * its length in metres times the ground's multiplier (difficult terrain doubles it). Paths come back string-pulled:
 * a few straight segments rather than a staircase of nodes.
 */
struct ADVENTURINGSIM_API FSimPathMap
{
	FSimPos Origin;
	int32 MoverId = INDEX_NONE;
	double MoverRadius = 0.4;
	int32 NavWidth = 0;
	int32 NavHeight = 0;
	/** Cheapest cost in metres to each lattice node; negative = not reached. */
	TArray<double> NodeCost;
	/** The node each node was reached from; INDEX_NONE = straight from Origin. */
	TArray<int32> Parent;
	/**
	 * Every lattice node (SimGeo::NavStep apart, keyed by node column and row) whose centre the mover can reach and stop
	 * on, with its cost: the stand spots the AI and card targeting try, half a metre apart rather than a tile. SpotAt
	 * gives a key's point.
	 */
	TMap<FIntPoint, double> Spots;

	/** What the map was built against, so GetPath can straighten paths without the state. */
	FSimGrid Grid;
	TArray<FSimPos> BlockerPositions;
	TArray<double> BlockerRadii;

	/** The node a point falls in, or INDEX_NONE off the lattice. */
	int32 NodeIndex(const FSimPos& Point) const;
	FSimPos NodeCentre(int32 Index) const;
	/** The point of a Spots key (a node's column and row). */
	static FSimPos SpotAt(const FIntPoint& Node) { return FSimPos((Node.X + 0.5) * SimGeo::NavStep, (Node.Y + 0.5) * SimGeo::NavStep); }

	/** The mover could walk to Point and stop there. */
	bool IsReachable(const FSimPos& Point) const;
	/** Cost to walk to Point (its node, then straight to it), or -1. */
	double GetCost(const FSimPos& Point) const;

	/** Path from Origin to Goal as waypoints, excluding Origin, ending exactly on Goal. False if Goal isn't reachable. */
	bool GetPath(const FSimPos& Goal, TArray<FSimPos>& OutPath) const;

	/** Can a circle of the mover's size stand at Point against the map's snapshot? */
	bool IsSpotClear(const FSimPos& Point) const;
	/** Swept circle from A to B is clear against the map's snapshot. */
	bool IsSegmentClear(const FSimPos& A, const FSimPos& B) const;
};

/**
 * Movement rules (gridless):
 *  - Walk anywhere along straight segments; a move costs its length in metres, doubled over difficult terrain.
 *  - Walls and low walls block: the mover's circle (SimGeo::RadiusForSize) can't overlap them.
 *  - Every other living unit blocks, allies included (playtest 1), and a move can't end overlapping one.
 */
namespace SimPathfinding
{
	/** Can Mover stand at Point (on the map, clear of walls and every other living unit)? */
	ADVENTURINGSIM_API bool CanEndOn(const FSimState& State, const FSimUnit& Mover, const FSimPos& Point);

	/** Can Mover sweep straight from A to B without touching a wall or another living unit? */
	ADVENTURINGSIM_API bool CanWalk(const FSimState& State, const FSimUnit& Mover, const FSimPos& A, const FSimPos& B);

	/** Movement cost of walking straight from A to B (terrain only). */
	ADVENTURINGSIM_API double StepCost(const FSimState& State, const FSimPos& A, const FSimPos& B);

	/** Dijkstra over the lattice from Mover's position. MaxCost < 0 means unlimited. */
	ADVENTURINGSIM_API void BuildPathMap(const FSimState& State, const FSimUnit& Mover, double MaxCost, FSimPathMap& OutMap);

	/**
	 * Validates waypoints for Mover from its current position: every segment walkable, the end clear, total cost
	 * within MaxCost (< 0: unlimited). Returns the total cost in metres, or -1 with OutError.
	 */
	ADVENTURINGSIM_API double ValidatePath(const FSimState& State, const FSimUnit& Mover, const TArray<FSimPos>& Path, double MaxCost, FString& OutError);

	/**
	 * Cuts a path down to what Budget metres of movement allow, stopping where the mover can stand (backing off along the
	 * path if the furthest point overlaps someone). OutPath is empty when no step is possible.
	 */
	ADVENTURINGSIM_API void TrimToBudget(const FSimState& State, const FSimUnit& Mover, const TArray<FSimPos>& FullPath, double Budget,
		TArray<FSimPos>& OutPath);

	/**
	 * The nearest point to Around, no further than MaxDistance, where Mover can stand (Around itself if it will do): rings
	 * a quarter metre apart, each tried all the way round from straight up the map. False if there is none.
	 */
	ADVENTURINGSIM_API bool NearestFreeSpot(const FSimState& State, const FSimUnit& Mover, const FSimPos& Around, double MaxDistance, FSimPos& OutSpot);
}
