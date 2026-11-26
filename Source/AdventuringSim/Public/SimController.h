// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimCombatTypes.h"

struct FSimContent;
struct FSimState;

/**
 * Answers "what does this unit do next?". AI, scripted test controllers and
 * (later) players all implement this. Controllers must be deterministic for a
 * given state so fights replay exactly.
 */
class ADVENTURINGSIM_API ISimController
{
public:
	virtual ~ISimController() = default;

	/** Called repeatedly during a unit's turn until it returns EndTurn. */
	virtual FSimCommand ChooseCommand(const FSimState& State, const FSimContent& Content, int32 UnitId) = 0;

	/**
	 * A reaction window opened for one of this controller's units (Decision.ReactorId).
	 * State is the fight at that moment. Return an index into Decision.Options, or INDEX_NONE to pass.
	 * Default: take the first option.
	 */
	virtual int32 ChooseReaction(const FSimState& State, const FSimContent& Content, const FSimDecision& Decision)
	{
		return Decision.Options.Num() > 0 ? 0 : INDEX_NONE;
	}
};

/**
 * Baseline AI for the prototype: greedy, one action at a time, no lookahead.
 *  1. Take the most valuable action from where it stands: the basic attack on the weakest target in
 *     reach, or any card in hand, scored by SimCards::EstimateValue (expected damage, statuses, Guard ...).
 *  2. Otherwise walk to the nearest tile it can attack from, if that is within this turn's movement.
 *  3. Otherwise play a movement card that puts it in attack position, or walk as far as it can.
 *  4. Brace if it ends next to an enemy with its quick action unused, then end turn.
 * It respects Taunted, ignores opportunity attacks and cover when moving, and never holds cards back.
 * Later steps replace it with a utility planner that uses state copies for lookahead.
 */
class ADVENTURINGSIM_API FSimBasicAI : public ISimController
{
public:
	/**
	 * Step 0, before the list above: a unit with a pending committed intent (enemies, see SimIntents)
	 * plays it, walking into range first if needed, or retargets the same card; only then falls back.
	 * Off: intents are still committed and scored, but ignored (for A/B runs in the harness).
	 */
	bool bFollowIntents = true;

	virtual FSimCommand ChooseCommand(const FSimState& State, const FSimContent& Content, int32 UnitId) override;

	/**
	 * Reacts whenever it can, preferring Protective Instinct, then Intercept (only for an ally who
	 * is bloodied or less armored), then Parry, Dodge, Overwatch and opportunity attacks.
	 */
	virtual int32 ChooseReaction(const FSimState& State, const FSimContent& Content, const FSimDecision& Decision) override;
};
