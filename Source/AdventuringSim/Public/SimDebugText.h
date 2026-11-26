// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"

struct FSimContent;
struct FSimEvent;
struct FSimState;

/** Plain-text views of sim state for logs, commandlets and test failures. */
namespace SimDebugText
{
	/**
	 * The grid with units drawn on it. Party members are 1-9, enemies A-Z,
	 * in unit order. Terrain uses the FSimGrid::FromAscii legend.
	 */
	ADVENTURINGSIM_API FString DrawGrid(const FSimState& State);

	/** One line per unit: glyph, name, team, level, HP, Armor, Evasion, accuracy, speed, initiative, gear. */
	ADVENTURINGSIM_API FString DescribeUnits(const FSimState& State, const FSimContent& Content);

	/** One readable line for a combat event, e.g. "R2  [1] Grukk hits [B] Bandit Archer (14 vs 13)". Empty for events not worth logging. */
	ADVENTURINGSIM_API FString DescribeEvent(const FSimState& State, const FSimEvent& Event);
}
