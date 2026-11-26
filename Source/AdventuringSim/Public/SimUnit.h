// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimAttributes.h"
#include "SimCombatTypes.h"
#include "SimTypes.h"

struct FSimContent;
struct FSimUnitTemplate;

/** Numbers derived from attributes, level, class and gear when a unit is built. */
struct ADVENTURINGSIM_API FSimDerivedStats
{
	int32 MaxHP = 1;
	int32 Armor = 0;
	int32 Evasion = 10;
	int32 Accuracy = 0;
	/** Flat bonus added to weapon damage: the governing attribute modifier. */
	int32 DamageBonus = 0;
	int32 Speed = 6;
	int32 InitiativeBonus = 0;
	int32 CritRangeMin = 20;
	int32 Proficiency = 2;
};

/** A status on a unit. Durations count the affected unit's own turns and tick down when its turn ends. */
struct ADVENTURINGSIM_API FSimStatusInstance
{
	ESimStatus Status = ESimStatus::Count;
	int32 Duration = 1;
	/** Who applied it. Taunted and Marked point at the taunter / marker. */
	int32 SourceId = INDEX_NONE;
	int32 Magnitude = 0;
};

/** One combatant in a fight. Plain data; copied freely with FSimState. */
struct ADVENTURINGSIM_API FSimUnit
{
	int32 Id = INDEX_NONE;
	FName TemplateId;
	FString Name;
	ESimTeam Team = ESimTeam::Enemy;

	bool bHero = false;
	FName Class;
	FName Race;
	ESimTier Tier = ESimTier::Standard;
	ESimSize Size = ESimSize::Medium;
	int32 Level = 1;

	/** Final scores, race bonuses included. */
	FSimAttributes Attributes;
	ESimAttribute GoverningAttribute = ESimAttribute::Might;

	FName MainHand;
	FName OffHand;
	FName Armor;

	TArray<FName> Tags;

	FSimDerivedStats Stats;

	FIntPoint Position = FIntPoint::ZeroValue;
	int32 HP = 1;
	/** Temporary damage absorption from cards and basic actions. */
	int32 Guard = 0;

	/** Initiative total rolled at the start of combat. */
	int32 Initiative = 0;
	FSimTurnBudget Budget;

	// ---- Cards ----
	/** The deck list as built (card ids, singleton). */
	TArray<FName> Deck;
	TArray<FName> DrawPile;
	TArray<FName> Hand;
	TArray<FName> DiscardPile;

	// ---- Resource (Fury, Energy, ...) ----
	FName Resource;
	int32 ResourceCurrent = 0;
	int32 ResourceMax = 0;
	/** -1 = start each fight full. */
	int32 ResourceStart = 0;
	int32 ResourcePerTurn = 0;

	TArray<FSimStatusInstance> Statuses;

	/** Built-in reactions (class basics and path features). Opportunity attacks are implied by a melee weapon. */
	TArray<ESimReaction> Reactions;

	ESimPath Path = ESimPath::None;
	/** Turns started this fight (Stunned turns included). 0 = hasn't acted yet, which gives an opening. */
	int32 TurnsTaken = 0;
	/** Cards drawn since this unit's last turn ended (Reckless Impulse plays these as bonus actions). */
	TArray<FName> FreshDraws;
	/** Resource gained on landing melee damage / on taking damage (Fury). */
	int32 ResourceOnMeleeHit = 0;
	int32 ResourceOnDamaged = 0;

	bool IsAlive() const { return HP > 0; }
	bool IsBloodied() const { return HP * 2 <= Stats.MaxHP; }

	const FSimStatusInstance* FindStatus(ESimStatus Status) const
	{
		return Statuses.FindByPredicate([Status](const FSimStatusInstance& Instance) { return Instance.Status == Status; });
	}
	bool HasStatus(ESimStatus Status) const { return FindStatus(Status) != nullptr; }
	bool HasReaction(ESimReaction Reaction) const { return Reactions.Contains(Reaction); }
	/** Free to react right now: alive, not Stunned, reaction unused this round. */
	bool CanReact() const { return IsAlive() && !Budget.bReactionUsed && !HasStatus(ESimStatus::Stunned); }
};

/** Builds runtime units from templates, applying race, class, gear and the formulas in SimFormulas. */
struct ADVENTURINGSIM_API FSimUnitFactory
{
	/**
	 * @param LevelOverride  Use this level instead of the template's (0 or less = keep the template's).
	 * @return false with messages in OutErrors if the template references unknown content.
	 */
	static bool Build(const FSimContent& Content, const FSimUnitTemplate& Template, int32 LevelOverride,
		FSimUnit& OutUnit, TArray<FString>& OutErrors);
};
