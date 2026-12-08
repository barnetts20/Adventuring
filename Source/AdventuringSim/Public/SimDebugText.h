// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"

struct FSimContent;
struct FSimGrid;
struct FSimPos;
struct FSimEvent;
struct FSimState;

/** Plain-text views of sim state for logs, commandlets and test failures. */
namespace SimDebugText
{
	/** The FSimGrid::FromAscii character for the ground at a point: # blocks, c low, ~ difficult, ^ high, . open. */
	ADVENTURINGSIM_API TCHAR GroundGlyph(const FSimGrid& Grid, const FSimPos& Point);

	/**
	 * The field as a character map, one character per 1.5 m square read at its middle, with units drawn on it. Party
	 * members are 1-9, enemies A-Z, in unit order. Ground uses the FSimGrid::FromAscii legend.
	 */
	ADVENTURINGSIM_API FString DrawGrid(const FSimState& State);

	/**
	 * A battlefield's ground at 0.5 m a character: # blocks, c low wall or rubble (blocks, gives cover), ~ difficult,
	 * 0-9 ground height in whole metres where it isn't flat, . open.
	 */
	ADVENTURINGSIM_API FString DrawTerrain(const FSimGrid& Grid);

	/** One line per unit: glyph, name, team, level, HP, Armor, Evasion, accuracy, speed, initiative, gear. */
	ADVENTURINGSIM_API FString DescribeUnits(const FSimState& State, const FSimContent& Content);

	/** One readable line for a combat event, e.g. "R2  [1] Grukk hits [B] Bandit Archer (14 vs 13)". Empty for events not worth logging. */
	ADVENTURINGSIM_API FString DescribeEvent(const FSimState& State, const FSimEvent& Event);
}
