// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimCombatTypes.h"

struct FSimCardDef;
struct FSimContent;
struct FSimState;
struct FSimUnit;

/**
 * Committed enemy intents (design doc, Enemies, Monster decks and intents).
 *
 *  - At the start of each round, after draws, every living enemy commits one intent: the card
 *    (or basic attack) it plans to use as its primary action, and the target. Planning is a
 *    deterministic heuristic and uses no RNG, so committing never shifts any roll.
 *  - A boss's second turn in a round commits a fresh intent at its start, once the first is resolved.
 *  - On its turn the AI plays the intent if it can, walking into position first if needed;
 *    otherwise it retargets the same card, or falls back to its normal choices.
 *  - The sim records how each intent played out (IntentResolved events) so the harness can
 *    measure how often plans survive contact.
 */
namespace SimIntents
{
	/** Primary-slot cards aimed at an enemy or at the player itself, without movement. */
	ADVENTURINGSIM_API bool IsIntentCard(const FSimCardDef& Card);

	/**
	 * The intent Unit would commit right now, planning for its next turn: full movement, a fresh
	 * action budget and its turn-start resource. Candidates are the basic attack and every intent
	 * card in hand against every enemy within movement + reach; the best estimated value wins
	 * (bloodied targets are preferred; Taunted units plan against their taunter). If nobody is in
	 * reach, it plans a basic attack on the nearest enemy and walks toward it.
	 * False if there is nothing to plan against.
	 */
	ADVENTURINGSIM_API bool PlanIntent(const FSimState& State, const FSimContent& Content, const FSimUnit& Unit, FSimIntent& OutIntent);

	/** Start of round: closes last round's leftovers (Abandoned) and commits a new intent for every living enemy. */
	ADVENTURINGSIM_API void CommitIntents(FSimState& State, const FSimContent& Content, TArray<FSimEvent>& OutEvents);

	/** Start of a unit's turn: an enemy whose intent this round is already resolved (a boss's second turn) plans again. */
	ADVENTURINGSIM_API void OnTurnStarted(FSimState& State, const FSimContent& Content, int32 UnitId, TArray<FSimEvent>& OutEvents);

	/**
	 * After a command resolved: the actor's pending intent is Kept or Retargeted when the intended
	 * card (or basic attack) was used, and Fallback when the primary action went to something else.
	 * bPrimaryUsedBefore: the actor's primary slot state before the command.
	 */
	ADVENTURINGSIM_API void NoteCommand(FSimState& State, const FSimContent& Content, const FSimCommand& Command,
		bool bPrimaryUsedBefore, TArray<FSimEvent>& OutEvents);

	/** The unit's turn ended or was skipped: a still-pending intent is Abandoned. */
	ADVENTURINGSIM_API void NoteTurnEnded(FSimState& State, int32 UnitId, TArray<FSimEvent>& OutEvents);

	ADVENTURINGSIM_API const TCHAR* ToString(ESimIntentOutcome Outcome);
}
