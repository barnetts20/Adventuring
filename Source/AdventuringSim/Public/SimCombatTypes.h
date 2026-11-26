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
