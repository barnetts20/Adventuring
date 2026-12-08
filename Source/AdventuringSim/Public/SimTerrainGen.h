// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimGeo.h"
#include "SimGrid.h"

struct FSimState;

/** The kinds of organic battlefield the generator can make. */
enum class ESimTerrainKind : uint8
{
	/** Rolling ground, boulders, trees, patches of brush and broken field walls. */
	Wilds,
	/** Winding cave: rock grown by a cellular automaton round a carved passage, a smooth outline of wall segments. */
	Cave,
	/** Ruined buildings at any angle: thin walls with doors and breaches, rubble, pillars. */
	Ruin,
};

/** What to generate (gridless phase 4, Sam 2026-12-01: "organic or non organic zones ... actual terrain gen algos"). */
struct ADVENTURINGSIM_API FSimTerrainParams
{
	ESimTerrainKind Kind = ESimTerrainKind::Wilds;
	/** Map size in metres. */
	double Width = 36.0;
	double Height = 24.0;
	/** Height difference between the lowest and highest ground, in metres. */
	double Hills = 1.5;
	/** Multiplies the number of boulders, trees, buildings and rubble. */
	double Clutter = 1.0;
};

/**
 * Organic battlefield generators. They write geometry straight into an FSimGrid: a heightfield, wall segments with a
 * thickness, solid polygons, patches of difficult ground and (caves) a rock mask. Every map leaves a
 * clear spawn area on the west and east edges joined by a walkable route for a Large unit, so any fight can be played on
 * one (ApplyToFight).
 */
namespace SimTerrainGen
{
	/** Parses "wilds", "cave" or "ruin" (any case). False for anything else. */
	ADVENTURINGSIM_API bool ParseKind(const FString& Text, ESimTerrainKind& OutKind);
	ADVENTURINGSIM_API const TCHAR* KindName(ESimTerrainKind Kind);

	/** Generates a map. Same params and seed, same map. False with OutError if no connected layout was found. */
	ADVENTURINGSIM_API bool Generate(const FSimTerrainParams& Params, uint64 Seed, FSimGrid& OutGrid, FString& OutError);

	/** Where each side's spawn area is centred (west for the party, east for everyone else). */
	ADVENTURINGSIM_API FSimPos WestAnchor(const FSimGrid& Grid);
	ADVENTURINGSIM_API FSimPos EastAnchor(const FSimGrid& Grid);

	/** A circle of Radius can walk from A to B on the 0.5 m lattice (terrain only, no units). */
	ADVENTURINGSIM_API bool AreConnected(const FSimGrid& Grid, const FSimPos& A, const FSimPos& B, double Radius);

	/**
	 * Replaces a fight's ground with a generated map and places its living units again: the party in the west spawn
	 * area, everyone else in the east, front line (whoever stood nearest the other side) nearest the middle. Call before
	 * StartCombat. False with OutError if the map couldn't be made or someone couldn't be placed.
	 */
	ADVENTURINGSIM_API bool ApplyToFight(FSimState& State, const FSimTerrainParams& Params, uint64 Seed, FString& OutError);
}
