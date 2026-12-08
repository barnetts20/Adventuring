// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimCombatTypes.h"

struct FSimContent;
struct FSimState;
class ISimController;

/** One unit's numbers for one fight. */
struct ADVENTURINGSIM_API FSimUnitFightStats
{
	int32 UnitId = INDEX_NONE;
	FString Name;
	ESimTeam Team = ESimTeam::Neutral;
	ESimPath Path = ESimPath::None;
	/** HP lost plus Guard absorbed, dealt to the other side (poison counts for whoever applied it). */
	int32 DamageDealt = 0;
	int32 DamageTaken = 0;
	/** Enemies this unit dropped. */
	int32 Downs = 0;
	int32 Turns = 0;
	int32 CardsPlayed = 0;
	/** Basic weapon attacks (Strike / Stab), for hand pressure: cards against basic actions. */
	int32 BasicAttacks = 0;
	int32 ReactionsUsed = 0;
	/** Damage this unit's reactions stopped (Parry, Protective Instinct), before Armor. */
	int32 DamagePrevented = 0;
	/** Hits this unit took in an ally's place (Intercept, Protective Instinct). */
	int32 BlowsTakenForAllies = 0;
	/** HP this unit restored, to anyone on its side (overhealing not counted). */
	int32 HealingDone = 0;
	/** Guard this unit's cards gave to others on its side (after the shared cap). */
	int32 GuardGiven = 0;
	/** Healer counters (class roles rework): Foretell heals fired, the ones whose target was still up after the blow
	 *  (downs prevented), Warding Prayer uses, Redemptions and Divine Boosts. */
	int32 ForetellsFired = 0;
	int32 DownsPrevented = 0;
	int32 WardingPrayers = 0;
	int32 Redemptions = 0;
	int32 DivineBoosts = 0;
	/** Turns an enemy started under a control status this unit applied (Slowed, Rooted, Stunned, Silenced, Marked), one per status. */
	int32 ControlTurns = 0;
	bool bAlive = false;

	/** Snapshots taken as each round begins (index 0 = round 1): resource and hand size. Down units stop recording. */
	TArray<int32> ResourceByRound;
	TArray<int32> HandByRound;
};

/** Number of ESimReaction values, for arrays indexed by reaction. */
inline constexpr int32 SimReactionKinds = static_cast<int32>(ESimReaction::Forewarn) + 1;

struct ADVENTURINGSIM_API FSimFightResult
{
	ESimTeam Winner = ESimTeam::Neutral;
	int32 Rounds = 0;
	bool bTimedOut = false;

	int32 PartyHPStart = 0;
	int32 PartyHPEnd = 0;
	int32 PartyAlive = 0;
	int32 EnemyAlive = 0;

	int32 Commands = 0;
	/** Commands the rules rejected (the runner ends that unit's turn instead). Should stay 0. */
	int32 RejectedCommands = 0;
	FString FirstRejection;

	int32 Attacks = 0;
	int32 Hits = 0;
	int32 Crits = 0;
	int32 OpportunityAttacks = 0;

	/** Cards played by each side. */
	int32 PartyCardsPlayed = 0;
	int32 EnemyCardsPlayed = 0;
	/** Reaction decisions offered to each side (doc target: 2 or fewer prompts a round for the party). */
	int32 PartyReactionPrompts = 0;
	int32 EnemyReactionPrompts = 0;
	/** Reactions actually used, opportunity attacks included. */
	int32 ReactionsUsed = 0;
	/**
	 * Party prompts split by reaction, indexed by ESimReaction (size SimReactionKinds). A prompt that offers
	 * two reactions counts for both, so the entries can add up to more than PartyReactionPrompts.
	 */
	TArray<int32> PartyPromptsByReaction;
	/** Party prompts answered with each reaction, indexed by ESimReaction. */
	TArray<int32> PartyChosenByReaction;

	/** Enemy intents committed, and how each played out (see SimIntents). Pending ones at the end aren't counted. */
	int32 IntentsCommitted = 0;
	int32 IntentsKept = 0;
	int32 IntentsRetargeted = 0;
	int32 IntentsFallback = 0;
	int32 IntentsAbandoned = 0;

	/** Party turns taken, and how many of them played at least one card (doc target: 50 to 70%). */
	int32 PartyTurns = 0;
	int32 PartyTurnsWithCard = 0;

	/** Per unit, in unit order. */
	TArray<FSimUnitFightStats> UnitStats;

	/** Filled only when the runner is asked to keep them. */
	TArray<FSimEvent> Events;
};

/** Plays a fight from a prepared state to the end with one controller per team. */
struct ADVENTURINGSIM_API FSimFightRunner
{
	struct FOptions
	{
		int32 MaxRounds = 30;
		/** Safety valve against a controller that never ends its turn. */
		int32 MaxCommandsPerTurn = 24;
		/** Safety valve for reaction chains inside one command. */
		int32 MaxDecisionsPerCommand = 32;
		bool bKeepEvents = false;
	};

	static FSimFightResult Run(FSimState& State, const FSimContent& Content, ISimController& PartyController,
		ISimController& EnemyController, const FOptions& Options);
};
