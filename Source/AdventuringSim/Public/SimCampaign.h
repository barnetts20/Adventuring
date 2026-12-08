// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimCombatTypes.h"
#include "SimRng.h"

struct FSimCardDef;
struct FSimContent;
struct FSimState;
struct FSimUnit;
class ISimController;

/**
 * Campaign state between fights (overworld design doc, build step 1): HP, carried resources, injuries,
 * deaths, the day, rests and the daily utility hand. Fights still start from a scenario; ApplyToFight
 * writes the party's condition onto the heroes before StartCombat and ReadFromFight takes it back after.
 *
 * Numbers here are first-pass placeholders, tuned with the Gauntlet harness mode.
 */
struct ADVENTURINGSIM_API FSimCampaignRules
{
	/** A short rest heals this percent of max HP (rounded up). */
	int32 ShortRestHealPercent = 25;
	int32 ShortRestsPerDay = 2;
	/** Resources that carry from fight to fight (e.g. Mana). Others reset each fight as they always have. */
	TArray<FName> CarriedResources;
	/** A short rest restores this percent of a carried resource's max (rounded up). */
	int32 ShortRestResourcePercent = 50;

	/** Each injury takes this percent of base max HP until it heals. */
	int32 InjuryMaxHPPercent = 10;
	/** A hero who goes down while already carrying this many injuries dies (death is permanent). */
	int32 InjuryLimit = 3;
	/** Injuries a camp heals per hero. Temples and camp activities can heal more later. */
	int32 CampInjuriesHealed = 1;
	/** Supplies a camp costs per living hero. Without them the camp only heals half and heals no injuries. */
	int32 CampSupplyCost = 1;

	/** Utility hand (Sam, 2026-11-28): 5 cards at the start of each day, 1 more on each short rest. */
	int32 UtilityHandSize = 5;
	int32 ShortRestUtilityDraw = 1;
	/** Draws past this are lost. */
	int32 MaxUtilityHand = 7;

	/**
	 * Card exhaustion (Sam, 2026-11-29): a combat card a hero plays (or discards as a cost, as for Mind Spike) is
	 * exhausted, out of its deck, until the next camp. A short rest brings back 1d(ShortRestRestoreSides) exhausted
	 * cards at random. Reaction cards (Intercept, Overwatch) aren't tracked yet.
	 */
	bool bExhaustCards = true;
	int32 ShortRestRestoreSides = 4;

	/**
	 * Sorcerer daily draft (Sam, 2026-11-29): a Wild Magic hero (Wild Sorcerer, Godtouched) fights with this many distinct
	 * cards drafted from its open pool (weighted by the pool's copies), the same draft all day, a fresh one after each camp.
	 * 0 = the old behaviour, the whole pool as the deck every fight (exhaustion barely touches it).
	 */
	int32 SorcererDraftSize = 25;

	/**
	 * After-battle prayers (Sam, 2026-11-28): after a won fight, Clerics still standing heal the party with their
	 * cards at no cost. Makes a party healer worth more.
	 */
	bool bAfterBattleHealing = true;
	TArray<FName> AfterBattleHealingClasses = { FName(TEXT("cleric")) };
	/**
	 * Which cards the prayers use:
	 *  0 every healing card in the hand at the end of the fight, plus healing basic actions
	 *  1 hand and discard (every card drawn this fight), plus healing basic actions
	 *  2 the whole deck, plus healing basic actions
	 *  3 reveal (Sam, 2026-11-29, the default): shuffle the whole deck, reveal level + rounds fought + governing
	 *    modifier cards, and cast up to level of the healing cards among them, best first
	 */
	int32 AfterBattleCardSource = 3;
	/**
	 * Several Clerics, reveal mode: 0 each prays on its own; 1 (default) only the highest-level Cleric prays and
	 * each other Cleric standing adds AfterBattleAssistCards to its reveal.
	 */
	int32 AfterBattleStacking = 1;
	int32 AfterBattleAssistCards = 2;

	/** Campaign encounter difficulty: enemies' max HP as a percent of the scenario's. 80 with one enemy removed puts a fresh
	 *  party at about 95% wins in Standard fights (Sam, 2026-11-29). Sites tune with it. */
	int32 EnemyHPPercent = 80;
	/** Campaign encounter difficulty: drop this many non-minion, non-boss enemies from each fight, last placed first.
	 *  1 by default (Sam, 2026-11-28: campaign fights somewhat easier than the one-off tuning scenarios). */
	int32 EnemiesRemoved = 1;

	/**
	 * Party size the encounters are budgeted for (class roles doc, build step 1). Scenarios are tuned for 4 heroes;
	 * each fight's regular enemies (Standard and Minion tier, after EnemiesRemoved) become
	 * round(count x PartySize / 4), with Elite and Boss units fixed. 0 or 4 leaves the fight as built.
	 * RunGauntlet treats 0 as the party's own size. It is the campaign's setting, so a hero dying doesn't shrink it.
	 */
	int32 PartySize = 0;

	/**
	 * Encounter tuning by tier (balance sweep, 2026-11-29). Elite and Boss units' max HP as a percent, applied on top of
	 * EnemyHPPercent. Elites and bosses don't multiply with the party the way regular enemies do, so
	 * LeaderHPPercentBySize scales them by party size as well: index = PartySize (0 counts as 4), missing or 0 = 100.
	 */
	int32 EliteHPPercent = 100;
	int32 BossHPPercent = 100;
	TArray<int32> LeaderHPPercentBySize;
	/** Regular (Standard and Minion) enemies' max HP percent by party size, on top of EnemyHPPercent; same indexing. */
	TArray<int32> RegularHPPercentBySize;
	/**
	 * Regular enemies come in whole units, and ScaleEnemiesToParty copies the first-placed (often the strongest) and cuts
	 * the last-placed, so the built fight can miss the budget. True scales the regular enemies' max HP so their total is
	 * the scenario's regular HP x PartySize / 4.
	 */
	bool bExactEnemyBudget = false;
	/**
	 * To-hit (Stats.Accuracy) and flat damage (Stats.DamageBonus) added by party size, for regular enemies and for elites and
	 * bosses. HP alone can't fix a boss against 3 heroes: it still acts as often and focuses fewer targets. Same indexing.
	 */
	TArray<int32> RegularAccuracyBySize;
	TArray<int32> RegularDamageBySize;
	TArray<int32> LeaderAccuracyBySize;
	TArray<int32> LeaderDamageBySize;
	/** Added to every enemy's to-hit (Stats.Accuracy) and flat damage bonus (Stats.DamageBonus). Per-encounter tuning sets these. */
	int32 EnemyAccuracyBonus = 0;
	int32 EnemyDamageBonus = 0;
};

/** One hero's condition across a campaign. */
struct ADVENTURINGSIM_API FSimHeroState
{
	FName TemplateId;
	FString Name;
	FName Resource;
	/** Racial trait (Tinkerer: +1 utility hand). */
	FName Trait;

	/** Max HP as built at the hero's level, before injuries. */
	int32 BaseMaxHP = 1;
	int32 HP = 1;
	int32 ResourceMax = 0;
	/** The carried resource's value; -1 = the class's own fight start (full for Mana). */
	int32 ResourceCurrent = -1;

	int32 Injuries = 0;
	int32 TimesDowned = 0;
	/** Combat cards out of the deck until the next camp (card ids; a deck holding two copies can lose both). */
	TArray<FName> Exhausted;
	bool bDead = false;

	/**
	 * Personality on the seven NPC axes (npcs.json "axes", -3 to 3), rolled when the hero joins and editable by the player
	 * (Sam, 2026-12-04: flavour only, no stat effects). Dialogue conditions, barks and hooks read it; rules never do.
	 */
	TMap<FName, int32> Personality;
	/** One background (npcs.json "backgrounds": soldier, acolyte...), rolled when the hero joins and editable; flavour, dialogue options and hooks only. */
	FName Background;

	/** Non-combat utility cards (card ids). The class pools land in build step 7; the hand rules work now. */
	TArray<FName> UtilityDeck;
	TArray<FName> UtilityDraw;
	TArray<FName> UtilityHand;
	TArray<FName> UtilityDiscard;

	/** Max HP after injuries, at least 1. */
	int32 MaxHP(const FSimCampaignRules& Rules) const;
	bool IsAlive() const { return !bDead; }
};

struct ADVENTURINGSIM_API FSimPartyState
{
	static constexpr uint64 UtilityStream = 101;
	static constexpr uint64 RecoveryStream = 102;

	TArray<FSimHeroState> Heroes;
	int32 Day = 1;
	int32 ShortRestsToday = 0;
	int32 Supplies = 0;
	uint64 Seed = 0;
	/** Utility deck shuffles only, so they never shift combat or loot rolls. */
	FSimRng UtilityRng;
	/** After-battle healing rolls. */
	FSimRng RecoveryRng;

	FSimHeroState* FindHero(FName TemplateId);
	const FSimHeroState* FindHero(FName TemplateId) const;
	int32 CountLiving() const;
	bool IsWiped() const { return CountLiving() == 0; }
	/** Living heroes' template ids in party order: the PartyOverride for FSimScenarioBuilder::Build. */
	TArray<FName> LivingTemplateIds() const;
};

/** What a fight did to the party. Indices are into FSimPartyState::Heroes. */
struct ADVENTURINGSIM_API FSimAfterFight
{
	ESimTeam Winner = ESimTeam::Neutral;
	TArray<int32> Downed;
	TArray<int32> Injured;
	TArray<int32> Died;
	/** After-battle prayers: cards and basic actions played, cards revealed (reveal mode), and HP they restored. */
	int32 RecoveryRevealed = 0;
	int32 RecoveryCards = 0;
	int32 RecoveryHP = 0;
};

/** Options for a run of fights with rests between them (the Gauntlet harness mode). */
struct ADVENTURINGSIM_API FSimGauntletOptions
{
	/** Played in order. Use scenarios of the party's level band. */
	TArray<FName> Scenarios;
	/** Hero template ids, front line first. */
	TArray<FName> Party;
	uint64 Seed = 1;
	FSimCampaignRules Rules;
	/** Short rest after each fight while the day allows one. */
	bool bShortRestBetween = true;
	/**
	 * When to take a short rest: 0 after every fight while the day allows one; 1 only when the next fight looks
	 * risky: the living party is below RestBelowPercent of its max HP, or any hero is below HeroRestBelowPercent of its own.
	 */
	int32 RestPolicy = 0;
	int32 RestBelowPercent = 75;
	int32 HeroRestBelowPercent = 50;
	/** RestPolicy 1 also rests when any hero has this many exhausted cards. */
	int32 ExhaustedRestAt = 8;
	/** Camp after every N fights (0 = never). A camp also starts the next day. */
	int32 CampEvery = 0;
	/** Endurance: play this many fights, cycling through Scenarios (0 = each scenario once). Stops early on a wipe. */
	int32 MaxFights = 0;
	int32 Supplies = 10;
	int32 MaxRounds = 30;
	/** Test decks at a rarity level (FSimUnitFactory::ApplyDeckProfile: common, uncommon, rare, legendary); None keeps the built decks. */
	FName DeckProfile;
};

struct ADVENTURINGSIM_API FSimGauntletFight
{
	FName Scenario;
	ESimTeam Winner = ESimTeam::Neutral;
	int32 Rounds = 0;
	int32 HeroesIn = 0;
	/** Party HP going in, coming out, and the party's injury-adjusted max going in. */
	int32 PartyHPStart = 0;
	int32 PartyHPEnd = 0;
	int32 PartyMaxHP = 0;
	int32 Downed = 0;
	int32 Died = 0;
	/** HP the after-battle prayers restored. */
	int32 RecoveryHP = 0;
	/** Exhausted cards per living hero going in, and cards exhausted by this fight. */
	double ExhaustedIn = 0.0;
	int32 CardsExhausted = 0;
	/** Rest taken after this fight: 0 none, 1 short rest, 2 camp. */
	int32 RestAfter = 0;
	/** Party healer counters in the fight (sum over heroes, see FSimUnitFightStats): HP healed, Guard given to allies,
	 *  Foretells fired and downs they prevented, Warding Prayers, Redemptions, Divine Boosts. */
	int32 HealedHP = 0;
	int32 GuardGiven = 0;
	int32 ForetellsFired = 0;
	int32 DownsPrevented = 0;
	int32 WardingPrayers = 0;
	int32 Redemptions = 0;
	int32 DivineBoosts = 0;
};

struct ADVENTURINGSIM_API FSimGauntletResult
{
	TArray<FSimGauntletFight> Fights;
	int32 FightsWon = 0;
	bool bWiped = false;
	/** The fight (1-based) in which the first hero died, 0 if nobody did. */
	int32 FirstDeathFight = 0;
	FSimPartyState FinalParty;
	TArray<FString> Errors;
};

namespace SimCampaign
{
	/** Builds each hero once to read its max HP and resource, then starts day 1 (deals the utility hands). */
	ADVENTURINGSIM_API bool CreateParty(const FSimContent& Content, const TArray<FName>& HeroTemplates, int32 Level, uint64 Seed,
		int32 Supplies, const FSimCampaignRules& Rules, FSimPartyState& OutParty, TArray<FString>& OutErrors);

	/**
	 * Writes the party's condition onto a built fight: the i-th living hero takes the i-th hero unit in State
	 * (build the state with LivingTemplateIds() as the party). Sets injury-adjusted max HP, carried HP and,
	 * for carried resources, the fight's starting resource. Call before StartCombat (FSimFightRunner::Run).
	 */
	ADVENTURINGSIM_API bool ApplyToFight(const FSimPartyState& Party, const FSimCampaignRules& Rules, FSimState& State, FString& OutError);

	/** The per-hero enemy budget: a 4-hero fight's regular enemy count scaled to PartySize, rounded half up. PartySize <= 0 keeps it. */
	ADVENTURINGSIM_API int32 ScaledRegularEnemyCount(int32 FourHeroCount, int32 PartySize);

	/** Whether a unit counts toward the per-hero budget: an enemy of Standard or Minion tier. Elites and bosses stay fixed. */
	ADVENTURINGSIM_API bool IsRegularEnemy(const FSimUnit& Unit);

	/**
	 * Applies the per-hero budget to a built fight (ApplyToFight calls it after EnemiesRemoved). Extra enemies copy
	 * the regular enemies in placement order, cycling, each on a free tile next to the one it copies (2 tiles out if
	 * those are full). A smaller party drops regular enemies last placed first, Standard before Minion.
	 */
	ADVENTURINGSIM_API bool ScaleEnemiesToParty(FSimState& State, int32 PartySize, FString& OutError);

	/**
	 * Takes HP and carried resources back after a fight. Party loss: every hero in it dies. Party win or a
	 * timeout: a downed hero gets back up on 1 HP with an injury, or dies if already at the injury limit.
	 */
	ADVENTURINGSIM_API FSimAfterFight ReadFromFight(FSimPartyState& Party, const FSimCampaignRules& Rules, const FSimState& State, ESimTeam Winner);

	/** Whether a card counts as a healing card for after-battle prayers: it heals an ally or the party, not just its player. */
	ADVENTURINGSIM_API bool IsHealingCard(const FSimCardDef& Card);

	/**
	 * After-battle prayers, on the party state after ReadFromFight, for a won fight: see AfterBattleCardSource.
	 * Single-target heals go to the hero missing the most HP, party heals to everyone. Adds to the recovery counts.
	 */
	ADVENTURINGSIM_API void AfterBattleHealing(FSimPartyState& Party, const FSimCampaignRules& Rules, const FSimContent& Content,
		const FSimState& State, FSimAfterFight& InOutAfter);

	/**
	 * Card exhaustion: every CardPlayed and CardDiscarded event of a hero's in Events exhausts that card, up to the
	 * copies in its deck this fight. Needs the fight's events (FSimFightRunner::FOptions::bKeepEvents). Returns the count.
	 */
	ADVENTURINGSIM_API int32 ExhaustPlayedCards(FSimPartyState& Party, const FSimCampaignRules& Rules, const FSimState& State,
		const TArray<FSimEvent>& Events);

	/** Heal, restore carried resources, draw utility cards. False with OutError once the day's short rests are used. */
	ADVENTURINGSIM_API bool ShortRest(FSimPartyState& Party, const FSimCampaignRules& Rules, FString& OutError);

	/** End the day: spend supplies, heal (fully with supplies, half without), heal injuries, start the next day. */
	ADVENTURINGSIM_API void Camp(FSimPartyState& Party, const FSimCampaignRules& Rules);

	/** Reshuffle every hero's utility deck and deal the day's hand. */
	ADVENTURINGSIM_API void StartDay(FSimPartyState& Party, const FSimCampaignRules& Rules);

	/** The hand a hero draws at the start of a day (Tinkerer: +1). */
	ADVENTURINGSIM_API int32 UtilityHandSize(const FSimHeroState& Hero, const FSimCampaignRules& Rules);

	/** Draws Count utility cards, reshuffling the discard when the draw pile runs out. Draws past the hand limit are discarded. */
	ADVENTURINGSIM_API void DrawUtility(FSimHeroState& Hero, int32 Count, const FSimCampaignRules& Rules, FSimRng& Rng);

	/** The "next fight looks risky" test for FSimGauntletOptions::RestPolicy 1. */
	ADVENTURINGSIM_API bool NeedsRest(const FSimPartyState& Party, const FSimGauntletOptions& Options);

	/** Plays the scenarios in order with the party's condition carried between them, until the party wipes or the list ends. */
	ADVENTURINGSIM_API FSimGauntletResult RunGauntlet(const FSimContent& Content, const FSimGauntletOptions& Options,
		ISimController& PartyController, ISimController& EnemyController);
}
