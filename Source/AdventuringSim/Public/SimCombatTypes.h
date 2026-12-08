// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimGeo.h"
#include "SimTypes.h"

/** What a unit has left this turn. Reset at the start of its turn (reaction: at the start of each round). */
struct ADVENTURINGSIM_API FSimTurnBudget
{
	/** Movement left this turn, in metres. */
	double MoveLeft = 0.0;
	bool bQuickUsed = false;
	/** Zealot: its Holy-hit heal is once per turn (SimFormulas::ZealotHolyHealRange). */
	bool bHolyHealUsed = false;
	bool bPrimaryUsed = false;
	/** Haste: primary actions left beyond the first. Spending a primary uses one of these before bPrimaryUsed. */
	int32 ExtraPrimaries = 0;
	/**
	 * Charmed or Confused this turn: the unit may only go after ForcedTargetId (INDEX_NONE: nobody, it stands there),
	 * which may be on its own side. Picked at the start of its turn.
	 */
	bool bForcedTurn = false;
	int32 ForcedTargetId = INDEX_NONE;
	bool bBonusUsed = false;
	bool bReactionUsed = false;
	bool bTurnEnded = false;
	/** Any movement this turn (Steady Aim and similar rules read this). */
	bool bMovedThisTurn = false;
	/** Steady (the Marksman): gave up this turn's movement to steady its aim (SimFormulas::SteadiedSpreadScale). */
	bool bSteadied = false;
	/** A once-per-turn path bonus (Exploit Opening, Steady Aim) has been used. */
	bool bPathBonusUsed = false;
	/** The once-per-turn Fury action (Fury Strike, Taunting Throw) has been used. */
	bool bFuryActionUsed = false;
	/** Fury Strike is armed: the next basic attack this turn adds +1[W] to its first swing. */
	bool bFuryStrikeReady = false;

	/** Use the primary slot: a Haste extra first, then the slot itself. */
	void SpendPrimary()
	{
		if (ExtraPrimaries > 0)
		{
			--ExtraPrimaries;
		}
		else
		{
			bPrimaryUsed = true;
		}
	}
};

enum class ESimCommandType : uint8
{
	/** Walk along Path: waypoints in metres, straight segments between them, excluding the start. Can be split around actions. */
	Move,
	/** Basic weapon attack (Strike / Stab) against TargetId. Primary slot. */
	Attack,
	/** Basic quick action: gain a small Guard until the start of your next turn. */
	Brace,
	/** Play CardId from hand at TargetId (unit) or TargetPos (a point), depending on the card. */
	PlayCard,
	EndTurn,
	/**
	 * Spend Fury on the Warrior's path action, once per turn, no action slot (tuning pass 7):
	 * Reckless Impulse arms Fury Strike, Protective Instinct makes a Taunting Throw at TargetId. See SimFormulas::FuryActionCost.
	 */
	FuryAction,
	/**
	 * Use one of the actor's class basic actions (FSimUnit::BasicActions): CardId names it, TargetId /
	 * TargetPos aim it like a card. Pays the cost and uses the slot, but never touches the hand.
	 */
	BasicAction,
	/**
	 * Turn to face TargetPos (any point; the unit faces straight at it) for SimFormulas::FaceMoveCost
	 * movement. No action slot. Facing decides who can be flanked from behind.
	 */
	Face,
};

/** One serializable player or AI decision. The same type will travel over the network for co-op. */
struct ADVENTURINGSIM_API FSimCommand
{
	ESimCommandType Type = ESimCommandType::EndTurn;
	int32 ActorId = INDEX_NONE;
	int32 TargetId = INDEX_NONE;
	TArray<FSimPos> Path;
	FName CardId;
	/** A point target (FSimPos::Unset when the command isn't aimed at one). */
	FSimPos TargetPos = FSimPos::Unset();
	/** PlayCard: the card's picks (FSimCardDef::PickKind): an enemy per missile or arrow, or the ally. */
	TArray<int32> TargetIds;
	/** Attack: which weapon loadout (Primary: the usual one if it reaches, else the other). */
	ESimLoadout Loadout = ESimLoadout::Primary;

	/**
	 * Answers to the reaction decisions this command opens, in the order they open:
	 * an index into FSimDecision::Options, or INDEX_NONE to pass. See SimCombat::ApplyCommandEx.
	 */
	TArray<int32> ReactionAnswers;

	/**
	 * Attack and PlayCard: extra resource offered to the actor's path bonus, used only if it triggers.
	 * Overchannel (Evoker): Mana, one more damage die per point on a damage spell. Righteous Smite (Zealot):
	 * Faith, 1d8 Holy per point on the first melee hit. Capped by SimFormulas::OverchannelCap / PathEmpowerCap and what the unit has.
	 */
	int32 Empower = 0;

	/** BasicAction Mind Spike: cards from hand to discard into it (at most SimFormulas::MindSpikeMaxDiscards). */
	TArray<FName> Discards;

	/** Waypoints in metres; a braced list of tiles reads as their centres. */
	static FSimCommand MakeMove(int32 ActorId, const TArray<FSimPos>& Path);
	static FSimCommand MakePlayCard(int32 ActorId, FName CardId, int32 TargetId = INDEX_NONE, FSimPos TargetPos = FSimPos::Unset(),
		const TArray<int32>& TargetIds = TArray<int32>());
	static FSimCommand MakeAttack(int32 ActorId, int32 TargetId, ESimLoadout Loadout = ESimLoadout::Primary);
	static FSimCommand MakeBrace(int32 ActorId);
	static FSimCommand MakeBasicAction(int32 ActorId, FName ActionId, int32 TargetId = INDEX_NONE, FSimPos TargetPos = FSimPos::Unset());
	/** TargetId: the enemy for Taunting Throw (Protective Instinct); Fury Strike ignores it. */
	static FSimCommand MakeFuryAction(int32 ActorId, int32 TargetId = INDEX_NONE);
	static FSimCommand MakeEndTurn(int32 ActorId);
	/** Turn toward Point (see ESimCommandType::Face). */
	static FSimCommand MakeFace(int32 ActorId, FSimPos Point);

	FString ToString() const;
};

enum class ESimEventType : uint8
{
	CombatStarted,
	InitiativeRolled,
	RoundStarted,
	TurnStarted,
	/** From / To: where the walk started and ended. Metres: distance walked. */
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
	/** Discarded from hand into Mind Spike. Name: card. Source: the caster. Value: dice it added. */
	CardDiscarded,
	/** Name: card. Target / To: what it was aimed at. */
	CardPlayed,
	/** Status: which. Value: duration. Source: who applied it. */
	StatusApplied,
	StatusExpired,
	/** Value: HP restored. */
	Healed,
	/** Name: resource. Value: change (+/-). Total: new amount. */
	ResourceChanged,
	/** Push / Pull / Move effects. From / To. Metres: how far. */
	ForcedMove,
	/** Value: 1 when a card lays terrain (0 if it had no room), or minus how many laid patches ran out. To: centre. Metres: radius. */
	TerrainChanged,
	/** The unit lost its turn (Stunned). */
	TurnSkipped,
	/** Name: reaction. Source: reactor. Target: the attacker or mover. Protective Instinct: Roll vs Total (chance to win, percent), bHit = won. */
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
	/** Name: FuryStrike, TauntingThrow or PressTheAttack (Target: who it was thrown at or pressed). Source: the Warrior. Value: Fury spent. */
	FuryAction,
	/**
	 * A unit started its turn under a control status (Slowed, Rooted, Stunned, Silenced, Marked).
	 * Source: who applied it. Target: the unit. Status: which. Metrics and Binding Weave read it.
	 */
	TurnUnderControl,
	/** A class basic action (Arcane Ward, Focus). Name: its card id. Source: the unit. Target: what it was aimed at. */
	BasicActionUsed,
	/** A Face command. Source: the unit. To: its new facing (a unit vector). Metres: movement spent. */
	FacingChanged,
	/** An illusion appeared (SourceId the caster, TargetId the new unit) or faded (Value 0, TargetId the illusion). */
	UnitSummoned,
	/**
	 * Collision combat: the path of a shot, swing, blast or jump, for the greybox and the log. Trace: its shape.
	 * Source: the attacker. Target: the unit it struck first (none for a miss). From / To: where it started and
	 * stopped. Metres: reach of a swing, radius of a blast. ArcFrom / ArcTo: a swing's sweep in degrees.
	 * bCover: stopped by a wall or cover. Name: the card or weapon.
	 */
	Traced,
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

	/** InitiativeRolled: total. Damaged: HP lost. GuardGained: amount. See the event types for the rest. */
	int32 Value = 0;
	/** The percentile roll (1-100, higher is better) for InitiativeRolled / AttackRolled. */
	int32 Roll = 0;
	/** AttackRolled: the hit chance in percent. Damaged: damage before Armor. */
	int32 Total = 0;
	/** AttackRolled: Evasion (with cover). Damaged: Armor applied after Piercing. */
	int32 Against = 0;
	/** Damaged: damage absorbed by Guard. */
	int32 Absorbed = 0;

	bool bHit = false;
	bool bCrit = false;
	/** AttackRolled: target had cover. */
	bool bCover = false;

	FSimPos From;
	FSimPos To;
	/** Moved / ForcedMove: metres travelled. FacingChanged: movement spent. TerrainChanged: radius. */
	double Metres = 0.0;

	/** CombatEnded: winning team (Neutral on a draw or timeout). */
	ESimTeam Team = ESimTeam::Neutral;

	/** Traced: the shape, and a swing's sweep in degrees. */
	ESimTraceKind Trace = ESimTraceKind::Shot;
	double ArcFrom = 0.0;
	double ArcTo = 0.0;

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
	/** Shown to the players: committed within SimFormulas::ReadTheFieldRange of a Warlord (Read the Field). */
	bool bRevealed = false;
	/** Broken by a Trickster (SimRules::BreakIntent): the unit doesn't plan again this round. */
	bool bBroken = false;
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
	/** Forewarn: the omen this option swaps in for the attack's percentile roll. */
	int32 Value = 0;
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
	/** AttackHit / AttackRolled: the attack's hit chance (percent) and its percentile roll. */
	int32 HitChance = 0;
	int32 Roll = 0;
	/** AttackHit / AttackRolled: the attacker's accuracy rating. */
	int32 Accuracy = 0;
	/** AttackRolled: the Evasion it was against, and the attacker's crit chance (percent). */
	int32 Against = 0;
	int32 CritChance = 5;
	bool bMeleeAttack = false;
	/** Movement windows: where the mover is leaving from or entering. */
	FSimPos Pos;
	TArray<FSimReactionOption> Options;
};
