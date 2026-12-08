// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimNpc.h"
#include "SimStory.h"

struct FSimWorldRules;
struct FSimWorld;
struct FSimAreaRules;
struct FSimUtilityContent;
struct FSimContent;
struct FSimWorldCampaign;
struct FSimPartyState;
struct FSimCampaignRules;
struct FSimSagaBible;

/**
 * The campaign generator, first slice (story step 4; Saved/Research/campaign-narrative-research.md sections 2-5).
 *
 * SimData/tropes.json holds a library of tropes (storylets with roles) and story shapes ("spines"). From a seed and the
 * world that seed makes, SimSaga::Generate picks a spine and a tone point, a primary front and secondary fronts (tropes
 * with threat clocks), and situations (tropes with only a quest), casts every role onto real NPCs and zones, and writes
 * a campaign bible: the premise and the campaign's factions, clocks, quests, the named NPCs it made and the skeleton
 * dialogue those NPCs speak. Everything with a mechanical consequence is decided here; text is template text with {role}
 * slots, which the LLM will later rewrite from the same facts. SimSaga::Apply turns a bible into the NPC and story rules
 * a campaign starts with, so generated content runs through exactly the same rules and validation as hand-written content.
 *
 * Deterministic: the same library, world rules and seed give the same bible. No LLM.
 */

/** The structural jobs a trope can do. */
enum class ESimTropeUse : uint8
{
	Spine,
	Front,
	Situation,
	Quest,
	Twist,
	Hook,
	Texture,

	Count
};

/** How a resolution is reached: the combat-to-social mix of a campaign. */
enum class ESimResolutionVia : uint8
{
	Fight,
	Social,
	Expose,
	Bargain,
	Sabotage,
	/** What happens when the party lets it go (a deadline's outcome). */
	Ignore,

	Count
};

/** A role a trope casts: an NPC (made from an archetype, or a hand-written named NPC that fits) or a zone. */
struct ADVENTURINGSIM_API FSimTropeRole
{
	FName Id;
	ESimRoleKind Kind = ESimRoleKind::Npc;
	/** NPC roles: who fits (any archetype if empty; every tag; each axis within its range). */
	TArray<FName> Archetypes;
	TArray<FName> Tags;
	TMap<FName, FIntPoint> Personality;
	/** NPC roles: the zone kinds they can live in. Zone roles: the kinds the zone can be. */
	TArray<FName> ZoneKinds;
	/** Zone roles: the zone of another role. */
	FName ZoneOf;
	/** NPC roles: where in their zone's area they are found. */
	FName Location;
	/** A made NPC: what they are called after their name, tags they carry, the hidden way they guard, how they fight, and their greeting. */
	TArray<FString> Titles;
	TArray<FName> GiveTags;
	bool bGuardsSecret = false;
	FName ExposedFlag;
	FName Fight;
	int32 Attitude = 0;
	FString Greeting;
};

/** A way a trope's quest can end, and how the NPCs the generator makes offer it. */
struct ADVENTURINGSIM_API FSimTropeResolution
{
	FName Outcome;
	ESimResolutionVia Via = ESimResolutionVia::Social;
	/** The NPC role whose talk offers it (None: reached by the quest's objectives or its deadline). */
	FName Role;
	FString Option;
	/** Offered only on this step (None: while the quest is active). */
	FName Step;
	/** Offered only once the party has this many clues to the quest's first conclusion. */
	int32 Clues = 0;
	/** Silver the option costs. */
	int32 Cost = 0;
	/** What the option does instead of ending the quest: "step:<id>" (a fight path, ended by that step's objectives). */
	FName Then;
};

/** A clue an NPC the generator makes gives when asked. */
struct ADVENTURINGSIM_API FSimTropeDialogueClue
{
	FName Clue;
	FName Role;
	FString Ask;
};

/** Same shape, new surface: who a role can be cast as. Only the fields set here change. */
struct ADVENTURINGSIM_API FSimTropeRoleChange
{
	TArray<FName> Archetypes;
	TArray<FName> ZoneKinds;
	FName Location;
	TArray<FString> Titles;
};

struct ADVENTURINGSIM_API FSimTropeVariation
{
	FName Id;
	int32 Weight = 1;
	TMap<FName, FSimTropeRoleChange> Roles;
};

/** A twist: what is true changes (a new conclusion text) and a new way out opens. Costs the campaign's twist budget. */
struct ADVENTURINGSIM_API FSimTropeSubversion
{
	FName Id;
	int32 Weight = 1;
	int32 BudgetCost = 1;
	FString Conclusion;
	TArray<FSimQuestOutcome> Outcomes;
	TArray<FSimTropeResolution> Resolutions;
};

struct ADVENTURINGSIM_API FSimTropeDef
{
	FName Id;
	FString Name;
	/**
	 * From the situation library ('situations' in a library file): a zone-level storylet, a quest with no clock that is
	 * never a front. Every other trope can lead a campaign (it has a clock and names the spines it can be primary of).
	 */
	bool bSituation = false;
	/**
	 * From the hook library ('hooks'): a hero's personal quest (story step 3), given to a hero whose background is in
	 * HookBackgrounds or who has one of HookTags. {hero} in its text is the hero's name. HookPass is told when another
	 * hero takes it over ({hero} left, {heir} takes it up); HookEpilogue when nobody can and it closes.
	 */
	bool bHook = false;
	TArray<FName> HookBackgrounds;
	TArray<FName> HookTags;
	FString HookPass;
	FString HookEpilogue;
	TArray<ESimTropeUse> Uses;
	/** For novelty accounting (betrayal, threat, mystery...). */
	FName Family;
	/** The spines it can be the primary front of. */
	TArray<FName> Spines;
	int32 Weight = 10;
	FIntPoint Grim = FIntPoint(-3, 3);
	FIntPoint Weird = FIntPoint(-3, 3);
	FName Scale;
	TArray<FName> Themes;
	/** Tone and content tags (for the player's override at campaign start). */
	TArray<FName> Content;
	TArray<FName> Incompatible;
	ESimQuestRank RewardRank = ESimQuestRank::Dangerous;
	TArray<FName> PackTags;
	FString LlmBrief;
	/** One line for the premise (role slots), and the role that is the villain. */
	FString Pitch;
	FName Villain;

	TArray<FSimTropeRole> Roles;
	/** Faction members can be roles: their cast NPCs join. */
	TArray<FSimFactionDef> Factions;
	TMap<FName, TArray<FName>> FactionMemberRoles;
	bool bHasClock = false;
	FSimClockDef Clock;
	TArray<FName> ClockRoles;
	bool bHasQuest = false;
	FSimQuestDef Quest;
	TArray<FName> QuestRoles;
	/** The NPC role that offers the quest, and what they say when they do. */
	FName Giver;
	FString OfferLine;
	TArray<FSimTropeDialogueClue> DialogueClues;
	TArray<FSimTropeResolution> Resolutions;
	TArray<FSimTropeVariation> Variations;
	TArray<FSimTropeSubversion> Subversions;

	bool Can(ESimTropeUse Use) const { return Uses.Contains(Use); }
	bool IsFront() const { return bHasClock && Can(ESimTropeUse::Front); }
	const FSimTropeRole* FindRole(FName RoleId) const;
	const FSimTropeResolution* FindResolution(FName Outcome) const;
};

/** Pacing for the clocks of a spine (placeholders until tuning). */
struct ADVENTURINGSIM_API FSimSagaClockPacing
{
	int32 Segments = 6;
	int32 EveryRests = 2;
	int32 OnFlee = 0;
	int32 DailyPercent = 5;
};

/** A story shape: how many fronts and situations, the twist budget, clock pacing, and the premise's frame. */
struct ADVENTURINGSIM_API FSimSpineDef
{
	FName Id;
	FString Name;
	int32 Weight = 1;
	FString Premise;
	FString Question;
	FString Vow;
	FString End;
	/** When the party ends the primary front (the vow fulfilled): {villain} is filled. */
	FString Epilogue;
	FIntPoint Secondary = FIntPoint(1, 1);
	/** Side situations per band (SimSaga::SituationBands of them: the campaign's arc, as the main clock advances). */
	FIntPoint Situations = FIntPoint(1, 2);
	FIntPoint Twists = FIntPoint(0, 1);
	FSimSagaClockPacing PrimaryClock;
	FSimSagaClockPacing SecondaryClock;
};

struct ADVENTURINGSIM_API FSimSagaLibrary
{
	TArray<FSimSpineDef> Spines;
	/** Tropes and the situation library together (FSimTropeDef::bSituation tells them apart). */
	TArray<FSimTropeDef> Tropes;
	TArray<FString> NpcNames;

	int32 NumSituations() const { return Tropes.FilterByPredicate([](const FSimTropeDef& Trope) { return Trope.bSituation; }).Num(); }
	int32 NumHooks() const { return Tropes.FilterByPredicate([](const FSimTropeDef& Trope) { return Trope.bHook; }).Num(); }

	bool IsLoaded() const { return Spines.Num() > 0 && Tropes.Num() > 0; }
	const FSimSpineDef* FindSpine(FName Id) const;
	const FSimTropeDef* FindTrope(FName Id) const;

	/** Adds a library file's spines, tropes, situations and names to Out (Source names the file in errors). */
	static bool LoadFromString(const FString& Json, FSimSagaLibrary& Out, TArray<FString>& OutErrors, const FString& Source = TEXT("tropes.json"));
	/** tropes.json, then the files its "include" list names (SimData/Tropes/*.json), in that order. */
	static bool LoadFromDirectory(const FString& Directory, FSimSagaLibrary& Out, TArray<FString>& OutErrors);
	/**
	 * Every reference holds (roles, archetypes, zone kinds, outcomes, clues, spines, incompatibilities), and each trope is
	 * valid content on its own: built with stand-in NPCs, its quest, clock and factions pass FSimStoryRules::Validate with
	 * the generated-quest rules (the Three Clue Rule is an error). Every quest has 2 or more ways to end, one not a fight;
	 * every clock can be set back by some outcome.
	 */
	bool Validate(const FSimNpcRules& NpcRules, const FSimWorldRules& WorldRules, TArray<FString>& OutErrors) const;
};

/** One trope as a campaign uses it: what it does, the surface and twist picked, and who and where it was cast onto. */
struct ADVENTURINGSIM_API FSimSagaPick
{
	FName Trope;
	ESimTropeUse Use = ESimTropeUse::Situation;
	bool bPrimary = false;
	FName Variation;
	FName Subversion;
	/** NPC roles: the named NPC's id. Zone roles: the zone index. Names: what the role is called (a name, or a zone's name). */
	TMap<FName, FName> CastNpcs;
	TMap<FName, int32> CastZones;
	TMap<FName, FString> Names;
	/** The archetype the villain role was cast as (None: the villain is a place). */
	FName VillainArchetype;
	/** A personal hook: the hero it was made for and their background. */
	FName Hero;
	FName Background;
	/** A side situation's band: 0 from the start; later ones are offered once the primary clock has advanced (SimSaga::BandClockMin). */
	int32 Band = 0;
	/** NPC roles played by an NPC an earlier pick made (the same innkeeper in two stories): not cast twice, but reused. */
	TArray<FName> Reused;
};

/** One finished (or started) campaign as the novelty ledger remembers it (research report 4.4). */
struct ADVENTURINGSIM_API FSimSagaLedgerEntry
{
	uint64 Seed = 0;
	FName Spine;
	FName Primary;
	TArray<FName> Tropes;
	TArray<FName> Twists;
	FName Villain;
};

/**
 * Cross-campaign memory: the last few campaigns' signatures. The generator weighs recently used tropes down
 * (1 - Decay^age), never repeats the last spine, keeps a primary trope out of the lead for PrimaryCooldown campaigns and a
 * twist out for TwistCooldown. Kept in the profile; a campaign's save keeps the ledger it was generated with.
 */
struct ADVENTURINGSIM_API FSimSagaLedger
{
	static constexpr int32 Keep = 12;
	static constexpr double Decay = 0.6;
	static constexpr int32 PrimaryCooldown = 3;
	static constexpr int32 TwistCooldown = 3;

	/** Oldest first. */
	TArray<FSimSagaLedgerEntry> Entries;

	/** Remembers a bible (dropping the oldest past Keep). */
	void Add(const FSimSagaBible& Bible);
	/** The weight factor for a trope used this many campaigns ago (1: unused in the ledger). */
	double TropeFactor(FName Trope) const;
	bool PrimaryCooling(FName Trope) const;
	bool TwistCooling(FName Twist) const;
	FName LastSpine() const { return Entries.Num() > 0 ? Entries.Last().Spine : NAME_None; }
	FString ToJson() const;
	static bool FromJson(const FString& Json, FSimSagaLedger& Out);
};

/** A campaign bible: the generator's whole output. */
struct ADVENTURINGSIM_API FSimSagaBible
{
	uint64 Seed = 0;
	FName Spine;
	/** The tone point: grim (+3) to hopeful (-3), weird (+3) to mundane (-3); and the scale. */
	int32 Grim = 0;
	int32 Weird = 0;
	FName Scale;
	TArray<FName> Themes;
	/** Filled template text (names in). The LLM will rewrite these. */
	FString Premise;
	FString Question;
	FString Vow;
	FString End;
	/** The primary clock's epilogue (FSimClockDef::EpilogueText). */
	FString Epilogue;
	TArray<FSimSagaPick> Picks;
	/** Named NPCs the generator made, the dialogue trees they speak, and hand-written named NPCs it cast. */
	TArray<FSimNamedNpcDef> Npcs;
	TArray<FSimDialogueTree> Trees;
	TArray<FName> AuthoredNpcs;
	/** Factions, clocks and quests, in the shapes of factions.json, clocks.json and quests.json. */
	FSimStoryRules Story;
	/** SimSaga::Fingerprint of the applied rules. */
	uint32 Fingerprint = 0;
	/** Made with each trope's own pacing (FSimSagaOptions::bTemplatePacing): no primary front, by design. */
	bool bTemplatePacing = false;
	/** The ledger it was generated against (empty: none). Regenerating needs the same one. */
	FSimSagaLedger Ledger;
	/** Twists the campaign could afford, and spent. */
	int32 TwistBudget = 0;

	const FSimSagaPick* Primary() const;
	/** The bible as JSON: the fact sheet the LLM layer will read (and the CampaignGen commandlet writes). */
	FString ToJson() const;
};

/** What to force, for tests and tools. By default nothing is forced. */
struct ADVENTURINGSIM_API FSimSagaOptions
{
	FName Spine;
	/** Tropes that must be used: the first as the primary front if it can be one, the rest as fronts or situations. */
	TArray<FName> Tropes;
	/** Use only the forced tropes. */
	bool bOnlyForced = false;
	/** Cast hand-written named NPCs that fit a role before making new ones (their own dialogue is kept). */
	bool bCastAuthored = false;
	/** Keep each trope's own clock pacing and quest kind (no spine pacing, no primary). */
	bool bTemplatePacing = false;
	/** Force a variation or subversion by id. */
	FName Variation;
	FName Subversion;
	/** Every trope as written (no variation), and no twists. (Not "none" ids: FName("none") is NAME_None.) */
	bool bNoVariation = false;
	bool bNoSubversion = false;
	/** Override the rolled tone point (the player's override at campaign start). INT32_MIN: rolled. */
	int32 Grim = MIN_int32;
	int32 Weird = MIN_int32;
	/** The novelty ledger to steer away from (null: none, as for seeded runs). Generate copies what it reads into the bible. */
	const FSimSagaLedger* Ledger = nullptr;
	/** The party: each hero gets a personal hook that fits their background (none: no hooks). Kept in the bible's story. */
	TArray<FSimHookHero> Heroes;
};

/** What the diversity report compares. */
struct ADVENTURINGSIM_API FSimSagaFeatures
{
	FName Spine;
	FName Primary;
	FName PrimaryFamily;
	FName VillainArchetype;
	FName Twist;
	FName Scale;
	TArray<FName> Tropes;
	/** Trope ids plus their variation and twist ids: the set the Jaccard distance is taken over. */
	TArray<FName> Signature;
	TArray<FName> Themes;
	int32 Fronts = 0;
	int32 Quests = 0;
	int32 Npcs = 0;
	int32 Grim = 0;
	int32 Weird = 0;
	/** Mean clues per conclusion, and the share of resolutions that are fights. */
	double ClueRedundancy = 0.0;
	double FightShare = 0.0;
};

/** How the pacing sim's party spends its days. */
enum class ESimSagaPolicy : uint8
{
	/** Rests every night where it stands and does nothing about any front (the worst case: how long until each doom). */
	Idle,
	/** Travels to a neighbouring zone each day, wins every fight, rests; still ignores the fronts. */
	Wander,
	/** As Wander, but runs from every fight (clocks that gain on flight). */
	Flee,

	Count
};

/** One clock as the pacing sim saw it. */
struct ADVENTURINGSIM_API FSimSagaClockPace
{
	FName Clock;
	bool bPrimary = false;
	int32 Segments = 0;
	/** The day each portent fired (0: not within the run), and the doom's. */
	TArray<int32> PortentDays;
	int32 DoomDay = 0;
	int32 Filled = 0;
};

struct ADVENTURINGSIM_API FSimSagaPace
{
	ESimSagaPolicy Policy = ESimSagaPolicy::Idle;
	int32 Days = 0;
	int32 Rests = 0;
	int32 Fights = 0;
	/** The campaign ended (a primary doom, or the party is gone). */
	bool bOver = false;
	TArray<FSimSagaClockPace> Clocks;
	/** Danger added to zones by the fronts (the world getting worse), at the end. */
	int32 DangerAdded = 0;
};

namespace SimSaga
{
	/** Side situations come in bands through a campaign (about one per level band: L1-4, 5-10, 11-16, 17-20). */
	constexpr int32 SituationBands = 4;
	/** The primary clock's segments filled before a band's situations are offered (band 0: from the start). */
	ADVENTURINGSIM_API int32 BandClockMin(int32 Band, int32 PrimarySegments);

	ADVENTURINGSIM_API const TCHAR* ToString(ESimSagaPolicy Policy);

	/**
	 * The clock pacing sim: plays a started campaign day by day under a scripted party policy, for up to MaxDays, and
	 * records when each portent and doom landed. Fights are won (or fled, under Flee) without being played.
	 */
	ADVENTURINGSIM_API FSimSagaPace Pace(FSimWorldCampaign& Campaign, FSimPartyState& Party, const FSimCampaignRules& PartyRules, ESimSagaPolicy Policy, int32 MaxDays,
		uint64 PolicySeed);

	ADVENTURINGSIM_API const TCHAR* ToString(ESimTropeUse Use);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimResolutionVia Via);

	/** Builds a bible from a seed (the world comes from the same seed, as FSimWorldCampaign::Start makes it). */
	ADVENTURINGSIM_API bool Generate(const FSimSagaLibrary& Library, const FSimWorldRules& WorldRules, const FSimNpcRules& NpcRules, uint64 Seed,
		const FSimSagaOptions& Options, FSimSagaBible& OutBible, TArray<FString>& OutErrors);

	/** The rules a campaign starts with: the base NPC rules with the bible's NPCs and trees (and only the hand-written named NPCs it cast), and its story. */
	ADVENTURINGSIM_API void Apply(const FSimSagaBible& Bible, const FSimNpcRules& BaseNpcRules, FSimNpcRules& OutNpcRules, FSimStoryRules& OutStory);

	/**
	 * The validity checks of the diversity report, on applied rules: FSimStoryRules::Validate (generated quests: Three
	 * Clue Rule as an error), every quest has 2+ ways to end and one is not a fight, every clock can be set back, every
	 * clock's faction exists (the intention check), no NPC is cast twice.
	 */
	ADVENTURINGSIM_API bool Check(const FSimSagaBible& Bible, const FSimSagaLibrary& Library, const FSimNpcRules& NpcRules, const FSimWorldRules& WorldRules,
		TArray<FString>& OutErrors);

	/**
	 * The same, in play: a campaign started on the applied rules binds every clock (none sleeps), places every NPC the
	 * generator made where it was cast, and can offer every quest (its roles bind).
	 */
	ADVENTURINGSIM_API bool CheckInWorld(const FSimSagaBible& Bible, const FSimWorldRules& WorldRules, const FSimAreaRules& AreaRules, const FSimNpcRules& NpcRules,
		const FSimStoryRules& Story, TArray<FString>& OutErrors);

	/** Canonical text of story content (order-free where order doesn't matter), for the golden test and fingerprints. */
	ADVENTURINGSIM_API FString Digest(const FSimStoryRules& Story);
	ADVENTURINGSIM_API FString DigestFaction(const FSimFactionDef& Faction);
	ADVENTURINGSIM_API FString DigestClock(const FSimClockDef& Clock);
	ADVENTURINGSIM_API FString DigestQuest(const FSimQuestDef& Quest);
	/** Of the story and the generated named NPCs (where they live). */
	ADVENTURINGSIM_API uint32 Fingerprint(const FSimStoryRules& Story, const FSimNpcRules& NpcRules);

	ADVENTURINGSIM_API FSimSagaFeatures Features(const FSimSagaBible& Bible, const FSimSagaLibrary& Library);
	/** 0 (the same) to 1: half Jaccard over the signatures, half the mean of normalised feature differences. */
	ADVENTURINGSIM_API double Distance(const FSimSagaFeatures& A, const FSimSagaFeatures& B);
}
