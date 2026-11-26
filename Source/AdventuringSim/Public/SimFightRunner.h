// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimCombatTypes.h"

struct FSimContent;
struct FSimState;
class ISimController;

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
	/** Party turns taken, and how many of them played at least one card (doc target: 50 to 70%). */
	int32 PartyTurns = 0;
	int32 PartyTurnsWithCard = 0;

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
		bool bKeepEvents = false;
	};

	static FSimFightResult Run(FSimState& State, const FSimContent& Content, ISimController& PartyController,
		ISimController& EnemyController, const FOptions& Options);
};
