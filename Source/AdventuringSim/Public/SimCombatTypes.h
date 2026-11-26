// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimTypes.h"

/** What a unit has left this turn. Reset at the start of its turn (reaction: at the start of each round). */
struct ADVENTURINGSIM_API FSimTurnBudget
{
	int32 MoveLeft = 0;
	bool bQuickUsed = false;
	bool bPrimaryUsed = false;
	bool bBonusUsed = false;
	bool bReactionUsed = false;
	bool bTurnEnded = false;
	/** Any movement this turn (Steady Aim and similar rules read this). */
	bool bMovedThisTurn = false;
	/** A once-per-turn path bonus (Exploit Opening, Steady Aim) has been used. */
	bool bPathBonusUsed = false;
};

enum class ESimCommandType : uint8
{
	/** Walk along Path (excludes the start tile). Can be split around actions. */
	Move,
	/** Basic weapon attack (Strike / Stab) against TargetId. Primary slot. */
	Attack,
	/** Basic quick action: gain a small Guard until the start of your next turn. */
	Brace,
	/** Play CardId from hand at TargetId (unit) or TargetTile, depending on the card. */
	PlayCard,
	EndTurn,
};

/** One serializable player or AI decision. The same type will travel over the network for co-op. */
struct ADVENTURINGSIM_API FSimCommand
{
	ESimCommandType Type = ESimCommandType::EndTurn;
	int32 ActorId = INDEX_NONE;
	int32 TargetId = INDEX_NONE;
	TArray<FIntPoint> Path;
	FName CardId;
	FIntPoint TargetTile = FIntPoint(-1, -1);

	/**
	 * Answers to the reaction decisions this command opens, in the order they open:
	 * an index into FSimDecision::Options, or INDEX_NONE to pass. See SimCombat::ApplyCommandEx.
	 */
	TArray<int32> ReactionAnswers;

	static FSimCommand MakeMove(int32 ActorId, const TArray<FIntPoint>& Path);
	static FSimCommand MakePlayCard(int32 ActorId, FName CardId, int32 TargetId = INDEX_NONE, FIntPoint TargetTile = FIntPoint(-1, -1));
	static FSimCommand MakeAttack(int32 ActorId, int32 TargetId);
	static FSimCommand MakeBrace(int32 ActorId);
	static FSimCommand MakeEndTurn(int32 ActorId);

	FString ToString() const;
};

enum class ESimEventType : uint8
{
	CombatStarted,
	InitiativeRolled,
	RoundStarted,
	TurnStarted,
	Moved,
	/** An opportunity attack was triggered (the attack itself follows as AttackRolled). */
	OpportunityAttack,
	AttackRolled,
	Damaged,
	GuardGained,
	UnitDowned,
	TurnEnded,
	CombatEnded,

	/** Name: card. Source: the drawing unit. */
	CardDrawn,
	/** Drawn with a full hand: straight to the discard pile. */
	CardBurned,
	/** Name: card. Target / To: what it was aimed at. */
	CardPlayed,
	/** Status: which. Value: duration. Source: who applied it. */
	StatusApplied,
	StatusExpired,
	/** Value: HP restored. */
	Healed,
	/** Name: resource. Value: change (+/-). Total: new amount. */
	ResourceChanged,
	/** Push / Pull / Move effects. From / To. Value: tiles. */
	ForcedMove,
	/** Value: tiles changed. To: center. */
	TerrainChanged,
	/** The unit lost its turn (Stunned). */
	TurnSkipped,
	/** Name: reaction. Source: reactor. Target: the attacker or mover. Protective Instinct: Roll / Total vs Against, bHit = won. */
	ReactionUsed,
	/** Name: path. Source: the unit. Target: who it hit. Value: extra weapon dice. */
	PathTriggered,
	/** An enemy committed its plan for the round (see FSimIntent). Name: card (None = basic attack). Target: intended target. */
	IntentCommitted,
	/** The intent played out. Name: card. Target: who it actually went at. Value: ESimIntentOutcome. */
	IntentResolved,
	/**
	 * Metrics only: a reaction stopped damage (Parry, Protective Instinct) or took a blow for an ally
	 * (Intercept, Protective Instinct). Source: the protector. Target: the original target.
	 * Value: damage stopped before Armor. bHit: the protector took the hit in the target's place.
	 */
	DamagePrevented,
};

/**
 * Something that happened. Presentation, logs and metrics read these; nothing
 * reads them back into the rules. Fields not used by a type stay at defaults.
 */
struct ADVENTURINGSIM_API FSimEvent
{
	ESimEventType Type = ESimEventType::CombatStarted;
	int32 Round = 0;
	int32 SourceId = INDEX_NONE;
	int32 TargetId = INDEX_NONE;

	/** InitiativeRolled: total. Damaged: HP lost. GuardGained: amount. Moved: tiles. See the event types for the rest. */
	int32 Value = 0;
	/** Natural d20 for InitiativeRolled / AttackRolled. */
	int32 Roll = 0;
	/** AttackRolled: attack total. Damaged: damage before Armor. */
	int32 Total = 0;
	/** AttackRolled: Evasion (with cover). Damaged: Armor applied after Piercing. */
	int32 Against = 0;
	/** Damaged: damage absorbed by Guard. */
	int32 Absorbed = 0;

	bool bHit = false;
	bool bCrit = false;
	/** AttackRolled: target had cover. */
	bool bCover = false;

	FIntPoint From = FIntPoint::ZeroValue;
	FIntPoint To = FIntPoint::ZeroValue;

	/** CombatEnded: winning team (Neutral on a draw or timeout). */
	ESimTeam Team = ESimTeam::Neutral;

	/** Card or resource id, for card and resource events. */
	FName Name;
	/** Status events. */
	ESimStatus Status = ESimStatus::Count;
};

/** How a committed intent played out. */
enum class ESimIntentOutcome : uint8
{
	Pending,
	/** The committed card (or basic attack) went at the committed target. */
	Kept,
	/** The committed card went at someone else (the target died, moved out of reach, or Taunt). */
	Retargeted,
	/** The unit used its primary action on something else (a basic attack, another card). */
	Fallback,
	/** The turn ended without a primary action (or the unit went down or was stunned first). */
	Abandoned,
};

/**
 * Committed intents (design doc, Enemies): at the start of each round every enemy secretly
 * picks the card it plans to play on its turn and who it is aimed at. On its turn it plays that
 * card if it can (moving into position first if needed); otherwise it retargets or falls back.
 * The intent is a plan for the primary action only; quick and bonus actions stay free.
 * Players will read intents through Premonition and similar effects (bRevealed).
 */
struct ADVENTURINGSIM_API FSimIntent
{
	int32 UnitId = INDEX_NONE;
	/** Card to play, or None for the basic attack. */
	FName CardId;
	/** Intended target unit; INDEX_NONE for Self cards. */
	int32 TargetId = INDEX_NONE;
	int32 Round = 0;
	ESimIntentOutcome Outcome = ESimIntentOutcome::Pending;
	/** Shown to the players. Nothing sets it yet. */
	bool bRevealed = false;
	/** The planner's value estimate (expected HP of damage), for logs and tuning. */
	float Value = 0.f;

	bool IsPending() const { return Outcome == ESimIntentOutcome::Pending; }
	bool IsBasicAttack() const { return CardId.IsNone(); }
};

/** One reaction a unit could take in a window. */
struct ADVENTURINGSIM_API FSimReactionOption
{
	ESimReaction Reaction = ESimReaction::None;
	/** Set when the reaction comes from a card in hand (played and discarded if chosen). */
	FName CardId;
};

/**
 * A paused rules question: "Reactor, do you react?". The sim never waits inside a
 * function; the command is rolled back and the caller resubmits it with one more
 * answer (FSimCommand::ReactionAnswers). Resolution is deterministic, so the replay
 * reaches the same window with the same rolls.
 */
struct ADVENTURINGSIM_API FSimDecision
{
	ESimReactionWindow Window = ESimReactionWindow::AttackDeclared;
	int32 ReactorId = INDEX_NONE;
	/** The attacker (attack windows) or the mover (movement windows). */
	int32 TriggerId = INDEX_NONE;
	/** Attack windows: who is being attacked. */
	int32 TargetId = INDEX_NONE;
	/** AttackHit: the attack's total and natural roll. */
	int32 AttackTotal = 0;
	int32 Natural = 0;
	bool bMeleeAttack = false;
	/** Movement windows: the tile the mover is leaving or entering. */
	FIntPoint Tile = FIntPoint::ZeroValue;
	TArray<FSimReactionOption> Options;
};
