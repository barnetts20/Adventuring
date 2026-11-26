// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"

struct FSimState;
struct FSimUnit;

/** Movement costs from one origin to every reachable tile, for one mover. */
struct ADVENTURINGSIM_API FSimPathMap
{
	FIntPoint Origin = FIntPoint::ZeroValue;
	TMap<FIntPoint, int32> Cost;
	TMap<FIntPoint, FIntPoint> Parent;

	bool IsReachable(const FIntPoint& Tile) const { return Cost.Contains(Tile); }
	int32 GetCost(const FIntPoint& Tile) const { return Cost.FindRef(Tile); }

	/** Path from Origin to Goal, excluding Origin. False if Goal isn't reachable. */
	bool GetPath(const FIntPoint& Goal, TArray<FIntPoint>& OutPath) const;
};

/**
 * Movement rules:
 *  - 8-way steps; difficult terrain costs 2.
 *  - Walls and low walls block. A diagonal step can't cut the corner of a blocking tile.
 *  - Allies can be passed through but not stopped on; living enemies block.
 */
namespace SimPathfinding
{
	/** Is one step from From to To (adjacent tiles) legal for Mover, ignoring the movement budget? */
	ADVENTURINGSIM_API bool CanStep(const FSimState& State, const FSimUnit& Mover, const FIntPoint& From, const FIntPoint& To);

	/** Can Mover finish its movement on Tile (no other living unit there)? */
	ADVENTURINGSIM_API bool CanEndOn(const FSimState& State, const FSimUnit& Mover, const FIntPoint& Tile);

	/** Movement cost of entering Tile. */
	ADVENTURINGSIM_API int32 StepCost(const FSimState& State, const FIntPoint& Tile);

	/** Dijkstra from Mover's position. MaxCost < 0 means unlimited. */
	ADVENTURINGSIM_API void BuildPathMap(const FSimState& State, const FSimUnit& Mover, int32 MaxCost, FSimPathMap& OutMap);

	/**
	 * Validates a full path for Mover from its current position: every step legal,
	 * the end tile free, total cost within MaxCost. Returns the total cost, or -1 with OutError.
	 */
	ADVENTURINGSIM_API int32 ValidatePath(const FSimState& State, const FSimUnit& Mover, const TArray<FIntPoint>& Path, int32 MaxCost, FString& OutError);
}
