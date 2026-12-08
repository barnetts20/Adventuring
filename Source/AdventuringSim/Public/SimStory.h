// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimRng.h"

class FJsonObject;
struct FSimWorldCampaign;
struct FSimNpcRules;
struct FSimWorldRules;
struct FSimFightResult;
struct FSimState;

/**
 * The campaign's story layer, step 1 (Saved/Research/step1-quests-history-journal-spec.md): quests with steps, clues
 * and branching outcomes, the typed campaign history, and the journal built from both.
 *
 * Quests live in SimData/quests.json. The procedural generator (step 4) writes the same shapes, and the LLM will later
 * rewrite only the text fields (quest, step, clue and outcome text), from the same facts. Text can name the quest's
 * roles as {role}; the quest fills them from its bindings.
 *
 * FSimWorldCampaign holds the state (FSimStory) and runs it: dialogue and verb effects (quest, clue, reward), conditions
 * (quest, step, clues), and the history events at the points it already logs.
 */

enum class ESimQuestKind : uint8
{
	/** The campaign's main vow. */
	Campaign,
	Faction,
	/** A hero's own drive (step 3). */
	Personal,
	Side,

	Count
};

/** Vow rank: how big the job is. It sets the reward tier (placeholder numbers until tuning). */
enum class ESimQuestRank : uint8
{
	Troublesome,
	Dangerous,
	Formidable,
	Extreme,
	Epic,

	Count
};

enum class ESimQuestStatus : uint8
{
	/** Never offered. */
	None,
	Offered,
	Active,
	Done,
	Failed,
	Abandoned,

	Count
};

enum class ESimObjectiveKind : uint8
{
	/** Target: a story flag is set. */
	Flag,
	/** Target: an NPC role. Talk to them. */
	Talk,
	/** Target: a zone role (or an NPC role: their zone). Get there. */
	Reach,
	/** Target: a zone role (or an NPC role: their zone). Finish its dungeon. */
	Clear,
	/** Target: a scenario family (bandit_ambush) or a scenario. Win a fight of it. */
	Win,
	/** Target: an NPC role. Beat them in a fight. */
	Defeat,
	/** Target: a conclusion. Find Count of its clues. */
	Learn,
	/** Count: silver to hand over. Paid when the step is done. */
	Coin,

	Count
};

enum class ESimRoleKind : uint8
{
	Npc,
	Zone
};

/** What a history event records. */
enum class ESimStoryEventType : uint8
{
	QuestOffered,
	QuestStarted,
	QuestStep,
	QuestEnded,
	QuestFailed,
	ClueFound,
	NpcMet,
	AttitudeBand,
	ZoneEntered,
	SecretFound,
	DungeonCleared,
	FightWon,
	FightLost,
	FightFled,
	HeroDowned,
	HeroNearDeath,
	BossDefeated,
	NpcDefeated,
	CheckFailedBadly,
	LongRest,
	RewardGained,
	/** Step 2: fronts and factions. */
	ClockAdvanced,
	ClockRevealed,
	Portent,
	Doom,
	ReputationBand,
	HookAdvanced,
	/** The main vow is fulfilled: the epilogue; and the party chose to play on after it. */
	Epilogue,
	CampaignContinued,

	Count
};

/** How the campaign's story ended (Sam, 2026-12-05: an epilogue when the main vow is fulfilled, then end or play on below L20). */
enum class ESimCampaignEnding : uint8
{
	None,
	/** The party ended the primary front: the vow is kept. */
	Victory,
	/** The primary doom landed. */
	Doom,

	Count
};


/** A reward. Coin goes to the party at once; the rest is queued as a grant for the party and deck code to hand out. */
struct ADVENTURINGSIM_API FSimRewardSpec
{
	int32 Coin = 0;
	/** A pick of this many cards from Band. */
	int32 Pick = 0;
	/** Packs of Band. */
	int32 Packs = 0;
	/** The rarity band for Pick and Packs (common, uncommon, rare, legendary). */
	FName Band;
	/** A named card. */
	FName Card;
	/** A piece of gear (a weapon or armor id). */
	FName Gear;
	/** Also the quest rank's own reward (SimStory::RankReward). */
	bool bRank = false;

	bool IsEmpty() const { return Coin == 0 && Pick == 0 && Packs == 0 && Card.IsNone() && Gear.IsNone() && !bRank; }
	/** The parts beyond coin (what the caller has to hand out). */
	bool HasItems() const { return Pick > 0 || Packs > 0 || !Card.IsNone() || !Gear.IsNone(); }
	/** "50 silver, a pick of 3 uncommon cards". */
	FString Describe() const;
};

/** A reward waiting for the party and deck code. */
struct ADVENTURINGSIM_API FSimRewardGrant
{
	FSimRewardSpec Reward;
	FName Quest;
	FString Why;
	int32 Day = 1;
};

/** Who or where a quest is about. Bound when the quest is offered or started. */
struct ADVENTURINGSIM_API FSimQuestRole
{
	FName Id;
	ESimRoleKind Kind = ESimRoleKind::Npc;
	/** Npc roles: a named NPC (npcs.json). */
	FName Npc;
	/** Zone roles: the zone of another role (an NPC's home, or a zone role). */
	FName ZoneOf;
	/** Zone roles: a zone of one of these kinds (picked from the campaign's seed). */
	TArray<FName> ZoneKinds;
	/** Zone roles: this zone exactly (the generator casts zones on the world it was made for). Its kind is in ZoneKinds. */
	int32 Zone = INDEX_NONE;
};

struct ADVENTURINGSIM_API FSimQuestObjective
{
	ESimObjectiveKind Kind = ESimObjectiveKind::Flag;
	FName Target;
	int32 Count = 1;
	/** Journal text (slots allowed). Empty: made from the kind and target. */
	FString Text;
};

struct ADVENTURINGSIM_API FSimQuestStep
{
	FName Id;
	FString Text;
	/** Done when any objective is met (else all of them). */
	bool bAny = false;
	TArray<FSimQuestObjective> Objectives;
	/** When the objectives are met: a step id, or an outcome id that ends the quest. None: the step waits for a quest effect. */
	FName Next;
	/** Story flags set as the step starts. */
	TArray<FName> Flags;
};

/** One clue, and where it can come from besides dialogue and verb effects (which name it with a "clue" effect). */
struct ADVENTURINGSIM_API FSimQuestClue
{
	FName Id;
	FString Text;
	/** The conclusion it points to (filled by the loader). */
	FName Conclusion;
	/** Found on a careful search (search mode) at a place: the home of an NPC role, or SearchAt in a zone role. */
	FName SearchRole;
	FName SearchAt;
	/** Passed on by anyone telling a rumour in this role's zone. */
	FName RumorRole;
	/** Found as soon as this story flag is set. */
	FName Flag;
};

/** Something the party can work out ("the priest is behind it"), and the clues that point to it. */
struct ADVENTURINGSIM_API FSimQuestConclusion
{
	FName Id;
	FString Text;
	TArray<FSimQuestClue> Clues;
};

struct ADVENTURINGSIM_API FSimQuestOutcome
{
	FName Id;
	FString Text;
	/** Ends the quest as failed, not done. */
	bool bFailed = false;
	FSimRewardSpec Reward;
	TArray<FName> Flags;
	/** Clocks set back (negative) or forward, and reputation with factions. */
	TMap<FName, int32> Clocks;
	TMap<FName, int32> Reputation;
};

struct ADVENTURINGSIM_API FSimQuestDef
{
	FName Id;
	FString Title;
	/** One line for the journal (slots allowed). */
	FString Summary;
	ESimQuestKind Kind = ESimQuestKind::Side;
	ESimQuestRank Rank = ESimQuestRank::Troublesome;
	TArray<FSimQuestRole> Roles;
	/** The first is where the quest starts. */
	TArray<FSimQuestStep> Steps;
	TArray<FSimQuestConclusion> Conclusions;
	TArray<FSimQuestOutcome> Outcomes;
	/** Days from the start after which it fails (0: none), with this outcome (None: plain failure). */
	int32 DeadlineDays = 0;
	FName DeadlineOutcome;
	/** Written by the generator: the Three Clue Rule is an error, not a warning. */
	bool bGenerated = false;

	const FSimQuestRole* FindRole(FName RoleId) const;
	const FSimQuestStep* FindStep(FName StepId) const;
	const FSimQuestOutcome* FindOutcome(FName OutcomeId) const;
	const FSimQuestConclusion* FindConclusion(FName ConclusionId) const;
	const FSimQuestClue* FindClue(FName ClueId) const;
};

/** How a clock's portent or doom changes the world, in existing data terms. */
enum class ESimWorldChangeKind : uint8
{
	/** Amount: added to the role zone's danger tier (1 to 10): harder foes on its roads and in its rests. */
	Danger,
	/** Amount: added to the role NPC's attitude, or every NPC's in the role zone. */
	Attitude,
	/** Name: a service (room, healing) nobody in the role zone offers any more. */
	CloseService,
	/** Amount: percent added to the prices of everyone in the role zone. */
	Prices,
	/** Name: a story flag set. */
	Flag,

	Count
};

struct ADVENTURINGSIM_API FSimWorldChange
{
	ESimWorldChangeKind Kind = ESimWorldChangeKind::Flag;
	/** The clock's role it acts on (a zone, or an NPC). */
	FName Role;
	FName Name;
	int32 Amount = 0;
};

/** A faction: who belongs to it, who it opposes, where the party starts with it. */
struct ADVENTURINGSIM_API FSimFactionDef
{
	FName Id;
	FString Name;
	/** Named NPCs (npcs.json ids) and NPC tags that make someone a member. */
	TArray<FName> MemberNpcs;
	TArray<FName> MemberTags;
	/** Reputation gained with this faction is half lost with these (and the other way round). */
	TArray<FName> Rivals;
	/** Starting reputation, -100 to 100. */
	int32 Start = 0;
};

/** A warning sign: at this many segments, the world changes. */
struct ADVENTURINGSIM_API FSimPortentDef
{
	int32 At = 1;
	FString Text;
	TArray<FSimWorldChange> Changes;
};

/** A threat clock (a front): a faction's or danger's agenda, ticking toward its doom unless the party sets it back. */
struct ADVENTURINGSIM_API FSimClockDef
{
	FName Id;
	FString Name;
	FName Faction;
	int32 Segments = 6;
	/** The campaign's main threat: only its doom may end the campaign. Hidden until revealed, like the others. */
	bool bPrimary = false;
	/** Shown from the start instead of waiting for a reveal (off by default, for any clock). */
	bool bStartRevealed = false;
	/** Who and where it is about (bound at the start, like quest roles). */
	TArray<FSimQuestRole> Roles;
	/** Ticks: one segment every this many long rests (0: never), on each fight the party loses or flees, and a percent chance each new day (a faction turn). */
	int32 TickEveryRests = 0;
	int32 TickOnFlee = 0;
	int32 DailyPercent = 0;
	TArray<FSimPortentDef> Portents;
	FString DoomText;
	TArray<FSimWorldChange> DoomChanges;
	/** The doom ends the campaign (primary clocks only). */
	bool bDoomEndsCampaign = false;
	/** Primary clocks: the epilogue when the party ends the threat (the vow fulfilled). Template text, role slots. Empty: a stock line. */
	FString EpilogueText;
	/** Hidden clocks come to light through these: a clue, a story flag, a rumour told in a role's zone, or the party reaching a role's zone (scouting). */
	TArray<FName> RevealClues;
	TArray<FName> RevealFlags;
	FName RevealRumorRole;
	FName RevealScoutRole;
};

/** A hero as the personal hooks see them (story step 3): template id, name, background id and the background's hook tags. */
struct ADVENTURINGSIM_API FSimHookHero
{
	FName Hero;
	FString Name;
	FName Background;
	TArray<FName> Tags;
};

/**
 * A personal hook the generator gave a hero: its quest (kind Personal), who it was made for, the backgrounds and tags
 * that fit it (a replacement hero who fits takes it over), and the filled lines for passing it on ({heir} is left for
 * the new hero's name) or closing it when nobody can.
 */
struct ADVENTURINGSIM_API FSimHeroHookDef
{
	FName Quest;
	FName Hook;
	FName Hero;
	FString HeroName;
	TArray<FName> Backgrounds;
	TArray<FName> Tags;
	FString Pass;
	FString Epilogue;

	/** Does a hero fit it: their background is one of its backgrounds, or a tag of theirs is one of its tags. */
	bool Fits(const FSimHookHero& Candidate) const;
};

/** Who holds a personal hook now, and whether it closed because nobody could take it up. */
struct ADVENTURINGSIM_API FSimHookOwner
{
	FName Quest;
	FName Hero;
	FString Name;
	bool bClosed = false;
};

struct ADVENTURINGSIM_API FSimStoryRules
{
	TArray<FSimQuestDef> Quests;
	/** factions.json and clocks.json (both optional). */
	TArray<FSimFactionDef> Factions;
	TArray<FSimClockDef> Clocks;

	const FSimFactionDef* FindFaction(FName Id) const;
	const FSimClockDef* FindClock(FName Id) const;

	/** Written by the campaign generator (SimSaga): its seed, story shape and the fingerprint of what it made (0: hand-written content). Saves check it. */
	uint64 SagaSeed = 0;
	FName SagaSpine;
	uint32 SagaFingerprint = 0;
	/** The novelty ledger the bible was generated against (FSimSagaLedger::ToJson; empty: none). */
	FString SagaLedger;
	/** The heroes the generator made personal hooks for (to generate the same bible again on load), and the hooks. */
	TArray<FSimHookHero> SagaHeroes;
	TArray<FSimHeroHookDef> HeroHooks;
	const FSimHeroHookDef* FindHeroHook(FName Quest) const;

	bool IsLoaded() const { return Quests.Num() > 0; }
	const FSimQuestDef* FindQuest(FName Id) const;
	/** The quest a clue belongs to (clue ids are unique across quests). */
	const FSimQuestDef* QuestOfClue(FName ClueId) const;
	const FSimQuestClue* FindClue(FName ClueId) const;

	static bool LoadFromString(const FString& QuestsJson, FSimStoryRules& Out, TArray<FString>& OutErrors);
	/** factions.json and clocks.json text (either may be empty). */
	static bool LoadFrontsFromStrings(const FString& FactionsJson, const FString& ClocksJson, FSimStoryRules& Out, TArray<FString>& OutErrors);
	static bool LoadFromDirectory(const FString& Directory, FSimStoryRules& Out, TArray<FString>& OutErrors);
	/**
	 * Every reference holds: roles, steps, outcomes, conclusions, named NPCs, zone kinds, and the quest, step, outcome,
	 * clue and conclusion names that dialogue and verbs use. Every clue has a carrier. The Three Clue Rule: a conclusion a
	 * step needs has at least 3 clues (a warning for hand-written quests, an error for generated ones).
	 */
	bool Validate(const FSimNpcRules& NpcRules, const FSimWorldRules& WorldRules, TArray<FString>& OutErrors, TArray<FString>& OutWarnings) const;
};

/** A quest as this campaign has it. */
struct ADVENTURINGSIM_API FSimQuestState
{
	FName Quest;
	ESimQuestStatus Status = ESimQuestStatus::None;
	FName Step;
	/** Event objectives of the current step (talk, reach, win, defeat): how many times each happened. */
	TArray<int32> Progress;
	/** Role to an NPC index (Npc roles) or a zone index (Zone roles). */
	TMap<FName, int32> Bindings;
	int32 DayOffered = 0;
	int32 DayStarted = 0;
	/** 0: no deadline. */
	int32 DeadlineDay = 0;
	int32 DayEnded = 0;
	FName Outcome;

	bool IsOpen() const { return Status == ESimQuestStatus::Offered || Status == ESimQuestStatus::Active; }
};

/** One thing that happened, typed, for the journal's timeline, story sifting at rests, epilogues and legends. */
struct ADVENTURINGSIM_API FSimStoryEvent
{
	int32 Day = 1;
	double Hour = 8.0;
	int32 Zone = INDEX_NONE;
	ESimStoryEventType Type = ESimStoryEventType::QuestOffered;
	/** Heroes involved, by name. */
	TArray<FString> Heroes;
	/** An NPC involved (index into the campaign's Npcs). */
	int32 Npc = INDEX_NONE;
	/** A scenario or unit template. */
	FName Unit;
	FName Quest;
	/** A number: a margin, an attitude, a count. */
	int32 Value = 0;
	FString Text;
};

/** What a fight did to the party, for the history (from FSimFightResult and the fight's end state). */
struct ADVENTURINGSIM_API FSimFightSummary
{
	/** Heroes on 0 HP at the end. */
	TArray<FString> Downed;
	/** Heroes still up but at a quarter of their HP or less. */
	TArray<FString> NearDeath;
	/** The hero who dropped the most foes, and how many. */
	FString TopHero;
	int32 TopDowns = 0;
	/** The fight was a boss (a dungeon's last room, or flagged by the caller). */
	bool bBoss = false;
	/** The party ran (a loss without a wipe). */
	bool bFled = false;
};

/**
 * A lasting change a portent or doom made to a zone: its danger (Amount: the tiers actually added, kept apart from the
 * generated world so a save can check the world and put the change back), and the attitude, services and prices of
 * people who turn up there later.
 */
struct ADVENTURINGSIM_API FSimZoneChange
{
	int32 Zone = INDEX_NONE;
	ESimWorldChangeKind Kind = ESimWorldChangeKind::Danger;
	FName Name;
	int32 Amount = 0;
};

/** A threat clock as this campaign has it. */
struct ADVENTURINGSIM_API FSimClockState
{
	FName Clock;
	int32 Filled = 0;
	bool bRevealed = false;
	/** Portents that have fired (by index into the def's), and the doom. */
	TArray<int32> PortentsFired;
	bool bDoom = false;
	/** The party ended the threat (set back by its full length or more): it never moves again. */
	bool bStopped = false;
	/** Long rests since the last rest tick. */
	int32 RestsSinceTick = 0;
	/** Role to an NPC index or a zone index. */
	TMap<FName, int32> Bindings;
};

struct ADVENTURINGSIM_API FSimStory
{
	TArray<FSimQuestState> Quests;
	/** Clues found, in order. */
	TArray<FName> Clues;
	/** Clues found per conclusion. */
	TMap<FName, int32> ConclusionClues;
	TArray<FSimStoryEvent> Events;
	/** Rewards beyond coin, waiting for the party and deck code (TakeRewards). */
	TArray<FSimRewardGrant> Rewards;
	/** Step 2: reputation per faction (-100 to 100), threat clocks, hooks (id to stage; hero hooks get their hero in step 3). */
	TMap<FName, int32> Reputation;
	TArray<FSimClockState> Clocks;
	TMap<FName, int32> Hooks;
	/** What portents and dooms did to zones, in order. */
	TArray<FSimZoneChange> ZoneChanges;
	/** Faction turns (the daily clock rolls). Seeded at the campaign's start. */
	FSimRng Rng;
	/** How the story ended, the day it did, and the epilogue (filled text). */
	ESimCampaignEnding Ending = ESimCampaignEnding::None;
	int32 EndingDay = 0;
	FString Epilogue;
	/** The epilogue is waiting for the player: end the campaign, or play on (below level 20). */
	bool bEpiloguePending = false;
	/** The party played on after the epilogue. */
	bool bContinued = false;
	/** Personal hooks: who holds each now (FSimWorldCampaign::UpdateHookHeroes), and the lines of those that closed. */
	TArray<FSimHookOwner> HookOwners;
	TArray<FString> HookEpilogues;

	const FSimHookOwner* FindHookOwner(FName Quest) const;
	const FSimClockState* FindClock(FName Id) const;
	FSimClockState* FindClock(FName Id);
	/** Segments filled (0 for an unknown clock). */
	int32 ClockFilled(FName Id) const;
	bool IsRevealed(FName Id) const;
	int32 ReputationWith(FName Faction) const;
	int32 HookStage(FName Hook) const;
	/** Danger tiers portents and dooms added to a zone. */
	int32 DangerShift(int32 Zone) const;

	const FSimQuestState* FindQuest(FName Id) const;
	FSimQuestState* FindQuest(FName Id);
	ESimQuestStatus StatusOf(FName Quest) const;
	/** The current step of an open quest (None otherwise). */
	FName StepOf(FName Quest) const;
	int32 CluesFor(FName Conclusion) const;
	bool HasClue(FName Clue) const { return Clues.Contains(Clue); }

	/**
	 * Hands out the waiting rewards the party can take at this level, and keeps the rest: a pick or pack from a band
	 * waits until the band's level gate (SimStory::BandLevel).
	 */
	TArray<FSimRewardGrant> TakeRewards(int32 PartyLevel);
};

struct ADVENTURINGSIM_API FSimJournalObjective
{
	FString Text;
	int32 Have = 0;
	int32 Need = 1;
	bool bDone = false;
};

struct ADVENTURINGSIM_API FSimJournalQuest
{
	FName Id;
	FString Title;
	FString Summary;
	ESimQuestKind Kind = ESimQuestKind::Side;
	ESimQuestStatus Status = ESimQuestStatus::None;
	FString StepText;
	TArray<FSimJournalObjective> Objectives;
	/** What the party knows: clues found, and conclusions it has enough for. */
	TArray<FString> Known;
	int32 DeadlineDay = 0;
	FString OutcomeText;
	/** A personal hook: the hero who holds it (empty otherwise). */
	FString Hero;
};

struct ADVENTURINGSIM_API FSimJournalClock
{
	FName Id;
	FString Name;
	FString Faction;
	int32 Filled = 0;
	int32 Segments = 1;
	bool bPrimary = false;
	bool bDoom = false;
	bool bStopped = false;
	/** The last warning sign seen (empty before the first). */
	FString LastPortent;
};

struct ADVENTURINGSIM_API FSimJournalFaction
{
	FName Id;
	FString Name;
	int32 Reputation = 0;
	FName Band;
};

/** The journal as plain data, for the screen and tests. */
struct ADVENTURINGSIM_API FSimJournal
{
	/** Offered and active quests. */
	TArray<FSimJournalQuest> Active;
	/** Done, failed and abandoned ones. */
	TArray<FSimJournalQuest> Finished;
	/** Notable events, oldest first (routine ones such as rests and minor fights left out). */
	TArray<FSimStoryEvent> Timeline;
	/** Threat clocks the party knows of (the primary one from day one). */
	TArray<FSimJournalClock> Clocks;
	/** Standing with each faction. */
	TArray<FSimJournalFaction> Factions;
	/** How the story ended (None while it runs), the day, the epilogue, and whether it waits for the player or they played on. */
	ESimCampaignEnding Ending = ESimCampaignEnding::None;
	int32 EndingDay = 0;
	FString Epilogue;
	bool bEpiloguePending = false;
	bool bContinued = false;
	/** Personal hooks that closed because their hero left and nobody could take them up. */
	TArray<FString> HookEpilogues;
};

namespace SimStory
{
	ADVENTURINGSIM_API const TCHAR* ToString(ESimQuestKind Kind);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimQuestRank Rank);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimQuestStatus Status);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimObjectiveKind Kind);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimStoryEventType Type);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimCampaignEnding Ending);
	/** Case-insensitive; false if unknown. */
	ADVENTURINGSIM_API bool StatusFromString(const FString& Text, ESimQuestStatus& Out);

	ADVENTURINGSIM_API const TCHAR* ToString(ESimWorldChangeKind Kind);
	/** Reputation bands: hated (-100 to -60), disliked (to -20), neutral (to 19), liked (20 to 59), honoured (60 and up). */
	ADVENTURINGSIM_API FName ReputationBand(int32 Reputation);
	/** The lowest reputation in a band, or false if the band is unknown. */
	ADVENTURINGSIM_API bool ReputationBandMin(FName Band, int32& OutMin);

	/** The level a rarity band's picks and packs unlock at (the 2 / 5 / 11 gates; common 1). Unknown bands: 1. */
	ADVENTURINGSIM_API int32 BandLevel(FName Band);
	/** Reads a reward object: { coin, pick, packs, band, card, gear, rank }. */
	ADVENTURINGSIM_API bool ParseReward(const FJsonObject& Obj, const FString& Where, FSimRewardSpec& Out, TArray<FString>& OutErrors);
	/** A rank's own reward (placeholder numbers until tuning). */
	ADVENTURINGSIM_API FSimRewardSpec RankReward(ESimQuestRank Rank);
	/** Whether the timeline shows this event (rests, minor fight wins and NPCs met are routine). */
	ADVENTURINGSIM_API bool IsNotable(const FSimStoryEvent& Event);

	/** Reads what a fight did to the party: its result and the state it ended in. */
	ADVENTURINGSIM_API FSimFightSummary SummarizeFight(const FSimFightResult& Result, const FSimState& End);

	/** The journal for a campaign. */
	ADVENTURINGSIM_API FSimJournal BuildJournal(const FSimWorldCampaign& Campaign);
}
