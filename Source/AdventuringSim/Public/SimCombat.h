// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimCombatTypes.h"

struct FSimContent;
struct FSimState;

/**
 * The turn loop and command resolution. All functions mutate the state they
 * are given and append to Events; nothing else is touched.
 *
 * Flow: StartCombat -> (GetActiveUnits -> ApplyCommand)* until IsOver.
 *
 * Turn structure (design doc, Turn structure):
 *  - Initiative is d20 + initiative bonus, highest first; ties go to higher Agility, then lower unit id.
 *  - Party members adjacent in the order share one turn group and may act in any order within it.
 *    Enemies act one at a time.
 *  - Each turn: Move (split freely around actions), one Quick, one Primary, one Bonus.
 *    One Reaction per round, used on other units' turns.
 *  - Leaving a melee enemy's reach provokes an opportunity attack if it has its reaction.
 */
namespace SimCombat
{
	ADVENTURINGSIM_API void StartCombat(FSimState& State, TArray<FSimEvent>& OutEvents);

	/** Units in the current turn group that are alive and haven't ended their turn, in initiative order. */
	ADVENTURINGSIM_API void GetActiveUnits(const FSimState& State, TArray<int32>& OutUnitIds);

	/** Validates and resolves one command. False (with OutError) leaves the state untouched. */
	ADVENTURINGSIM_API bool ApplyCommand(FSimState& State, const FSimContent& Content, const FSimCommand& Command,
		TArray<FSimEvent>& OutEvents, FString& OutError);

	ADVENTURINGSIM_API bool IsOver(const FSimState& State);

	/** Sorts InitiativeOrder from each unit's Initiative value (exposed for tests). */
	ADVENTURINGSIM_API void SortInitiativeOrder(FSimState& State);

	/** End (exclusive) of the turn group that starts at InitiativeOrder[Start] (exposed for tests). */
	ADVENTURINGSIM_API int32 FindGroupEnd(const FSimState& State, int32 Start);
}
