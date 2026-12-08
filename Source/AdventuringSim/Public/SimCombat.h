// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimCombatTypes.h"

struct FSimCardDef;
struct FSimContent;
struct FSimForetoldHeal;
struct FSimState;
struct FSimUnit;

enum class ESimApplyResult : uint8
{
	Applied,
	Rejected,
	NeedsDecision,
};

/**
 * The turn loop and command resolution. All functions mutate the state they
 * are given and append to Events; nothing else is touched.
 *
 * Flow: StartCombat -> (GetActiveUnits -> ApplyCommand)* until IsOver.
 *
 * Turn structure (design doc, Turn structure):
 *  - Initiative is d20 + initiative bonus, highest first; ties go to higher Agility, then lower unit id.
 *  - Party members adjacent in the order share one turn group and may act in any order within it.
 *    Enemies act one at a time. Bosses have a second turn each round, BossSecondTurnInitiativeOffset lower,
 *    so a unit id can appear in InitiativeOrder twice.
 *  - At the start of each round every enemy commits an intent for its turn (SimIntents).
 *  - Each turn: Move (split freely around actions), one Quick, one Primary, one Bonus.
 *    One Reaction per round, used on other units' turns.
 *  - Leaving a melee enemy's reach provokes an opportunity attack if it has its reaction.
 *  - Reactions (opportunity attacks, Parry, Dodge, Protective Instinct, Intercept, Overwatch)
 *    are decisions: see ApplyCommandEx.
 */
namespace SimCombat
{
	/** Rolls initiative, deals opening hands, commits round 1's enemy intents and opens the first turn group. */
	ADVENTURINGSIM_API void StartCombat(FSimState& State, const FSimContent& Content, TArray<FSimEvent>& OutEvents);

	/** Units in the current turn group that are alive and haven't ended their turn, in initiative order. */
	ADVENTURINGSIM_API void GetActiveUnits(const FSimState& State, TArray<int32>& OutUnitIds);

	/**
	 * Validates and resolves one command.
	 *  - Applied: the state moved on; events were appended.
	 *  - Rejected: OutError says why; state and events untouched.
	 *  - NeedsDecision: resolution reached a reaction window that Command.ReactionAnswers
	 *    doesn't answer yet. State and events are rolled back; OutDecision says who is asked
	 *    what, and OutDecisionState (optional) is the state at that moment, for UI and AI.
	 *    Resubmit the same command with one more answer appended.
	 */
	ADVENTURINGSIM_API ESimApplyResult ApplyCommandEx(FSimState& State, const FSimContent& Content, const FSimCommand& Command,
		TArray<FSimEvent>& OutEvents, FString& OutError, FSimDecision& OutDecision, FSimState* OutDecisionState = nullptr);

	/**
	 * Whether the unit may take its Fury action now (Reckless Impulse: Fury Strike, which needs its attack
	 * still unused; Protective Instinct: Taunting Throw, which also needs a valid target; Battle Command: Press the Attack,
	 * on an ally within reach). Once per turn, costs SimFormulas::FuryActionCost Fury.
	 */
	ADVENTURINGSIM_API bool CanUseFuryAction(const FSimUnit& Unit, FString& OutError);

	/**
	 * Foretell (Oracle, a primary basic action whose command carries the heal card in Discards): whether Unit can bank
	 * Card now. It must be a heal for an ally or the party, affordable, with fewer than SimFormulas::ForetellMax banked.
	 */
	ADVENTURINGSIM_API bool IsForetellHeal(const FSimCardDef& Card);
	ADVENTURINGSIM_API bool CanForetell(const FSimUnit& Unit, const FSimCardDef& Card, FString& OutError);
	ADVENTURINGSIM_API FSimForetoldHeal MakeForetoldHeal(const FSimCardDef& Card);

	/**
	 * ApplyCommandEx with every open decision answered "take the first option" (react
	 * whenever possible). Convenient for tests and tools. False (with OutError) leaves the state untouched.
	 */
	ADVENTURINGSIM_API bool ApplyCommand(FSimState& State, const FSimContent& Content, const FSimCommand& Command,
		TArray<FSimEvent>& OutEvents, FString& OutError);

	ADVENTURINGSIM_API bool IsOver(const FSimState& State);

	/** Sorts InitiativeOrder from each unit's Initiative value (exposed for tests). */
	ADVENTURINGSIM_API void SortInitiativeOrder(FSimState& State);

	/** End (exclusive) of the turn group that starts at InitiativeOrder[Start] (exposed for tests). */
	ADVENTURINGSIM_API int32 FindGroupEnd(const FSimState& State, int32 Start);
}
