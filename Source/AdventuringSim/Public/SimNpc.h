// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimChecks.h"
#include "SimRng.h"
#include "SimStory.h"

struct FSimContent;
struct FSimWorldRules;
struct FSimHeroState;
struct FSimPartyState;

/**
 * NPCs: their specs, the interaction verbs and dialogue trees (world content data specs doc, NPC section).
 *
 * Data lives in SimData/npcs.json (personality axes, attitude bands, archetypes, named NPCs), interactions.json (the
 * verbs any NPC answers to) and dialogue.json (trees). The same shapes are what the AI DM will write later, and they
 * go through the same validation. This file holds the specs, the NPC instance and the pure rules (DCs, conditions,
 * making an NPC); FSimWorldCampaign runs interactions and talks, since their effects reach the world.
 */

/** The fixed list of things an interaction or a dialogue option can do. Nothing outside it, whoever writes the spec. */
enum class ESimNpcEffectKind : uint8
{
	Attitude,    // Amount: change in attitude
	Coin,        // Amount: silver the party gains (negative: pays)
	Rumor,       // Amount: rumours told (each puts a zone on the map), limited by what the NPC knows
	SecretHere,  // Amount: hidden ways in this zone the NPC points out, if they know them
	Personality, // the party learns their traits
	Flag,        // Name: a story flag set
	Remember,    // Name: something the NPC remembers about the party (memory raises DCs)
	FightIf,     // Name: a trait; Threshold: at or above it, they fight (else they turn hostile)
	StealCoin,   // the party takes the NPC's coin
	Rest,        // a safe night's rest here
	Heal,        // the party is healed
	Quest,       // Name: a quest; Arg: what to do (offer, start, step:<id>, end:<outcome>, fail, abandon)
	Clue,        // Name: a clue, found
	Reward,      // Reward: given to the party (coin at once, the rest queued as a grant)
	Clock,       // Name: a threat clock; Amount: segments forward (negative: set back)
	Reputation,  // Name: a faction; Amount: change in the party's reputation with it
	Reveal,      // Name: a hidden threat clock the party now knows of
	Hook,        // Name: a story hook, moved on a stage (made at stage 1)

	Count
};

struct ADVENTURINGSIM_API FSimNpcEffect
{
	ESimNpcEffectKind Kind = ESimNpcEffectKind::Attitude;
	int32 Amount = 0;
	FName Name;
	int32 Threshold = 0;
	/** Quest: what to do. */
	FName Arg;
	/** Reward: what the party gets. */
	FSimRewardSpec Reward;
};

/** A check made against an NPC. DC = DC + Traits[axis] x the NPC's trait + the attitude band's shift + Memory penalties. */
struct ADVENTURINGSIM_API FSimNpcCheck
{
	ESimCheckKind Kind = ESimCheckKind::Social;
	TArray<FName> Skills;
	int32 DC = 12;
	TMap<FName, int32> Traits;
	/** Penalties for what the NPC remembers (deceived: +5). */
	TMap<FName, int32> Memory;

	bool IsSet() const { return Skills.Num() > 0; }
};

enum class ESimVerbLimit : uint8
{
	None,
	Once,
	Daily
};

/** An interaction verb (interactions.json). */
struct ADVENTURINGSIM_API FSimNpcVerbDef
{
	FName Id;
	FString Name;
	/** The lowest attitude band it works at. None: any, hostile included. */
	FName MinAttitude;
	ESimVerbLimit Limit = ESimVerbLimit::None;
	/** Whether the attitude band moves the DC (not for pickpocketing or reading someone). */
	bool bAttitudeCounts = true;
	/** Silver paid up front, win or lose. */
	int32 Cost = 0;
	/** A service the NPC has to offer (room, healing); its price is the NPC's. */
	FName Service;
	FSimNpcCheck Check;
	/** Effects without a check, or on a passed one. */
	TArray<FSimNpcEffect> Success;
	TArray<FSimNpcEffect> Failure;
};

struct ADVENTURINGSIM_API FSimNpcConditions
{
	FName MinAttitude;
	FName MaxAttitude;
	TArray<FName> Flags;
	TArray<FName> NotFlags;
	TArray<FName> Memory;
	TArray<FName> NotMemory;
	/** Quest id to the status it must have ("none": never offered). */
	TMap<FName, ESimQuestStatus> Quests;
	/** Quest id to the step it must be on. */
	TMap<FName, FName> Steps;
	/** Conclusion id to the clues for it the party must have found, at least. */
	TMap<FName, int32> Clues;
	/** Clock id to the segments it must have filled, at least. */
	TMap<FName, int32> ClockMin;
	/** Faction id to the lowest reputation (a band's floor, or a number). */
	TMap<FName, int32> ReputationMin;
	/** Clocks the party must know of. */
	TArray<FName> Revealed;
	/** Hook id to the stage it must have reached, at least. */
	TMap<FName, int32> HookMin;
	/** A living hero must have one of these backgrounds (npcs.json "backgrounds"). */
	TArray<FName> Backgrounds;
};

struct ADVENTURINGSIM_API FSimDialogueOption
{
	FString Text;
	FSimNpcConditions Conditions;
	int32 Cost = 0;
	FSimNpcCheck Check;
	/** Always, when chosen (before any check). */
	TArray<FSimNpcEffect> Effects;
	TArray<FSimNpcEffect> Success;
	TArray<FSimNpcEffect> Failure;
	/** The node it leads to; "end" (or None) closes the talk. */
	FName Next;
	/** Where a failed check leads; None: Next. */
	FName FailNext;
	bool bOnce = false;
};

struct ADVENTURINGSIM_API FSimDialogueNode
{
	FName Id;
	FString Line;
	TArray<FSimDialogueOption> Options;
};

struct ADVENTURINGSIM_API FSimDialogueTree
{
	FName Id;
	FName Start;
	TArray<FSimDialogueNode> Nodes;

	const FSimDialogueNode* FindNode(FName NodeId) const;
};

struct ADVENTURINGSIM_API FSimNpcAxis
{
	FName Id;
	FString Low;
	FString High;
};

struct ADVENTURINGSIM_API FSimAttitudeBand
{
	FName Id;
	int32 Min = -100;
	/** Added to the DC of checks made against an NPC in this band. */
	int32 DC = 0;
};

/** Fills the NPC slots areas.json names by role. */
struct ADVENTURINGSIM_API FSimNpcArchetype
{
	FName Id;
	TArray<FString> Roles;
	/** Trait ranges; unlisted axes roll -1 to 1. */
	TMap<FName, FIntPoint> Personality;
	int32 Rumours = 1;
	int32 CoinMin = 0;
	int32 CoinMax = 0;
	TArray<FName> Services;
	int32 RoomPrice = 5;
	int32 HealPrice = 10;
	/** The fight family they bring if a talk turns violent (bandit_ambush plays as bandit_ambush_l<level>). None: they turn hostile instead. */
	FName Fight;
	bool bKnowsSecrets = false;
	TArray<FName> Tags;
};

/** An NPC placed when the campaign starts (the big bad, quest givers). */
struct ADVENTURINGSIM_API FSimNamedNpcDef
{
	FName Id;
	FString Name;
	FString Role;
	FName Archetype;
	/** Placed in a zone of one of these kinds, at this place (or a place like it if the area has none). */
	TArray<FName> Kinds;
	FName Location;
	/** This zone exactly (the campaign generator places the NPCs it makes); INDEX_NONE: any zone of Kinds. */
	int32 Zone = INDEX_NONE;
	TMap<FName, int32> Personality;
	int32 Attitude = 0;
	FName Dialogue;
	/** -1: as the archetype, 0: no, 1: yes. */
	int32 KnowsSecrets = -1;
	/** None: the archetype's. */
	FName Fight;
	/** Guards the hidden way in their zone: when the party goes through it, ExposedFlag is set. */
	bool bGuardsSecret = false;
	FName ExposedFlag;
	TArray<FName> Tags;
};

/**
 * A hero's background (npcs.json "backgrounds"; Sam, 2026-12-05: one background tag per hero, rolled and editable, flavour only).
 * Dialogue options can need one ("conditions": { "backgrounds": ["soldier"] }) and the story generator can bind personal hooks to its tags.
 */
struct ADVENTURINGSIM_API FSimHeroBackground
{
	FName Id;
	FString Name;
	/** One line for the party sheet. */
	FString Text;
	/** Hook tags (law, faith, crime, trade, lore, wilds, war, court): what the story generator binds personal hooks to. */
	TArray<FName> Tags;
	/** Classes this background suits: they roll it three times as often. Empty: suits anyone. */
	TArray<FName> Classes;
	int32 Weight = 1;
};

struct ADVENTURINGSIM_API FSimNpcRules
{
	TArray<FSimNpcAxis> Axes;
	/** By Min, lowest first. */
	TArray<FSimAttitudeBand> Bands;
	/** Area disposition (friendly, neutral, wary) to starting attitude. */
	TMap<FName, int32> DispositionAttitude;
	TArray<FSimNpcArchetype> Archetypes;
	FName FallbackArchetype;
	TArray<FSimNamedNpcDef> Named;
	TArray<FSimNpcVerbDef> Verbs;
	TArray<FSimDialogueTree> Trees;
	TArray<FSimHeroBackground> Backgrounds;

	bool IsLoaded() const { return Archetypes.Num() > 0 && Bands.Num() > 0; }

	const FSimNpcArchetype* FindArchetype(FName Id) const;
	/** The archetype that fills a role (case doesn't matter), else the fallback. */
	const FSimNpcArchetype* ArchetypeForRole(const FString& Role) const;
	const FSimNpcVerbDef* FindVerb(FName Id) const;
	const FSimDialogueTree* FindTree(FName Id) const;
	const FSimNpcAxis* FindAxis(FName Id) const;
	const FSimHeroBackground* FindBackground(FName Id) const;
	/** Index of a band by id, INDEX_NONE if unknown. */
	int32 BandIndex(FName Id) const;
	/** Index of the band an attitude falls in. */
	int32 BandIndexFor(int32 Attitude) const;
	FName BandFor(int32 Attitude) const;

	/** Reads npcs.json, interactions.json and dialogue.json text. Reports every problem and keeps going past bad entries. */
	static bool LoadFromStrings(const FString& NpcsJson, const FString& VerbsJson, const FString& DialogueJson, FSimNpcRules& Out,
		TArray<FString>& OutErrors);
	static bool LoadFromDirectory(const FString& Directory, FSimNpcRules& Out, TArray<FString>& OutErrors);
	/** Skills, traits, bands, archetypes, trees, nodes and zone kinds named anywhere all exist; fights name real scenarios. */
	bool Validate(const FSimUtilityContent& Utility, const FSimWorldRules& WorldRules, const FSimContent& Content, TArray<FString>& OutErrors) const;
};

/** An NPC in the campaign: made from an archetype or a named spec, then changed by what the party does. */
struct ADVENTURINGSIM_API FSimNpc
{
	FName Id;
	FString Name;
	FString Role;
	FName Archetype;
	bool bNamed = false;
	int32 Zone = INDEX_NONE;
	int32 Location = INDEX_NONE;

	TMap<FName, int32> Personality;
	/** -100 to 100. */
	int32 Attitude = 0;
	int32 Coin = 0;
	/** Rumours they can still tell. */
	int32 Rumours = 0;
	bool bKnowsSecrets = false;
	TArray<FName> Services;
	int32 RoomPrice = 0;
	int32 HealPrice = 0;
	FName Fight;
	FName Dialogue;
	bool bGuardsSecret = false;
	FName ExposedFlag;
	TArray<FName> Tags;
	/** Named NPCs: the place they live at (placed when their zone's area is built). */
	FName HomeLocation;

	bool bMet = false;
	bool bPersonalityKnown = false;
	TArray<FName> Memory;
	/** Once-only verbs used, and the day each daily verb was last used. */
	TArray<FName> VerbsUsed;
	TMap<FName, int32> VerbDay;
	/** Once-only dialogue options used, as "node:index". */
	TArray<FString> OptionsUsed;

	int32 Trait(FName Axis) const
	{
		const int32* Value = Personality.Find(Axis);
		return Value ? *Value : 0;
	}
	bool Remembers(FName What) const { return Memory.Contains(What); }
};

namespace SimNpc
{
	ADVENTURINGSIM_API const TCHAR* ToString(ESimNpcEffectKind Kind);

	/** An NPC for an area's slot: the role's archetype rolls traits and coin; the area's disposition sets the attitude. */
	ADVENTURINGSIM_API FSimNpc Make(const FSimNpcRules& Rules, const FString& Name, const FString& Role, FName Disposition, FSimRng& Rng);
	/** A named NPC from its spec (traits it doesn't pin rolled from its archetype). */
	ADVENTURINGSIM_API FSimNpc MakeNamed(const FSimNpcRules& Rules, const FSimNamedNpcDef& Def, FSimRng& Rng);

	/** The DC of a check against this NPC. */
	ADVENTURINGSIM_API int32 CheckDC(const FSimNpcRules& Rules, const FSimNpc& Npc, const FSimNpcCheck& Check, bool bAttitudeCounts);
	/** Whether the attitude is at least the band (None: always). */
	ADVENTURINGSIM_API bool AtLeast(const FSimNpcRules& Rules, int32 Attitude, FName Band);
	/**
	 * Whether a dialogue option's conditions hold. Quest, step and clue conditions need Story (without it they fail);
	 * background conditions need PartyBackgrounds (the living heroes' backgrounds; without it they fail).
	 */
	ADVENTURINGSIM_API bool ConditionsHold(const FSimNpcRules& Rules, const FSimNpc& Npc, const FSimNpcConditions& Conditions, const TArray<FName>& StoryFlags,
		const FSimStory* Story = nullptr, const TArray<FName>* PartyBackgrounds = nullptr);

	/** Why a verb can't be used now (empty: it can). Day is the campaign day, for daily verbs. */
	ADVENTURINGSIM_API FString VerbBlocked(const FSimNpcRules& Rules, const FSimNpc& Npc, const FSimNpcVerbDef& Verb, int32 Day, int32 PartyCoin);
	/** What the verb costs this NPC's customer: its own cost, or the NPC's price for the service. */
	ADVENTURINGSIM_API int32 VerbCost(const FSimNpc& Npc, const FSimNpcVerbDef& Verb);

	/** The options of a node the party can pick now, by index into the node's options. */
	ADVENTURINGSIM_API TArray<int32> AvailableOptions(const FSimNpcRules& Rules, const FSimNpc& Npc, const FSimDialogueNode& Node, const TArray<FName>& StoryFlags,
		const FSimStory* Story = nullptr, const TArray<FName>* PartyBackgrounds = nullptr);

	/** Whether a dialogue option's next node ends the talk ("end" or none). */
	ADVENTURINGSIM_API bool IsEnd(FName Node);

	/** The party's words for an NPC's notable traits (at 2 or more either way): "warm, sly". */
	ADVENTURINGSIM_API FString DescribePersonality(const FSimNpcRules& Rules, const FSimNpc& Npc);
	/** The same words for any set of traits on the axes (a hero's): "brave, greedy"; Empty when none stands out. */
	ADVENTURINGSIM_API FString DescribeTraits(const FSimNpcRules& Rules, const TMap<FName, int32>& Traits, const FString& Empty);

	// ---- Hero personalities (Sam, 2026-12-04: rolled at creation, editable, flavour only) ----

	/** Traits on every axis, -3 to 3, leaning to the middle (the mean of two rolls), so strong traits stand out. */
	ADVENTURINGSIM_API TMap<FName, int32> RollPersonality(const FSimNpcRules& Rules, FSimRng& Rng);
	/**
	 * Rolls a personality for every hero who has none yet. Each hero's roll comes from the party seed and their template,
	 * so the same party always gets the same people and adding a hero never changes the others.
	 */
	ADVENTURINGSIM_API void RollHeroPersonalities(const FSimNpcRules& Rules, FSimPartyState& Party);
	/** The player edits a trait: clamped to -3..3. False if the axis isn't one of npcs.json's. */
	ADVENTURINGSIM_API bool SetHeroTrait(const FSimNpcRules& Rules, FSimHeroState& Hero, FName Axis, int32 Value);

	// ---- Hero backgrounds (Sam, 2026-12-05: one background tag, rolled at creation, editable, flavour only) ----

	/** A background for a hero of this class (None: any), weighted; backgrounds that suit the class count three times. None if there are none. */
	ADVENTURINGSIM_API FName RollBackground(const FSimNpcRules& Rules, FName Class, FSimRng& Rng);
	/**
	 * Rolls a background for every hero who has none yet, from the party seed and their template (its own stream, so it never moves
	 * their personality roll). Content finds each hero's class; without it every background is equally suited.
	 */
	ADVENTURINGSIM_API void RollHeroBackgrounds(const FSimNpcRules& Rules, FSimPartyState& Party, const FSimContent* Content = nullptr);
	/** The player picks a background. False if npcs.json has no such background. */
	ADVENTURINGSIM_API bool SetHeroBackground(const FSimNpcRules& Rules, FSimHeroState& Hero, FName Background);
	/** The living heroes' backgrounds, each once, in party order. */
	ADVENTURINGSIM_API TArray<FName> PartyBackgrounds(const FSimPartyState& Party);
	/** The hook tags of the living heroes' backgrounds, each once: what personal hooks can bind to. */
	ADVENTURINGSIM_API TArray<FName> PartyBackgroundTags(const FSimNpcRules& Rules, const FSimPartyState& Party);
	/**
	 * The living heroes as the story generator's personal hooks see them (FSimSagaOptions::Heroes when a saga starts,
	 * FSimWorldCampaign::UpdateHookHeroes when the party changes): template id, name, background and its hook tags.
	 */
	ADVENTURINGSIM_API TArray<FSimHookHero> HookHeroes(const FSimNpcRules& Rules, const FSimPartyState& Party);
	/** "Soldier" for the party sheet; empty without one. */
	ADVENTURINGSIM_API FString BackgroundName(const FSimNpcRules& Rules, FName Background);
}
