// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimArea.h"
#include "SimNpc.h"
#include "SimCampaign.h"
#include "SimRng.h"
#include "SimStory.h"
#include "SimWorld.h"
#include "SimZoneLayout.h"

struct FSimContent;
struct FSimSiteTemplates;

/**
 * A playable world campaign (world map build step 3): the state the world map screen shows and changes. The party is in
 * a zone's area, walks to its locations, takes on events, searches, enters the dungeon, leaves through the exit, picks
 * a destination on the map and travels there in chunks that stop for every fight. Fights are handed to the caller
 * (the combat director) and reported back. Pure rules, no engine: the greybox map screen drives it, the tests play it.
 *
 * The party itself (HP, cards, rests) stays with the caller and is passed in to the actions that use it.
 */

enum class ESimCampaignPhase : uint8
{
	/** In a zone's area: locations, events, searching, the dungeon, rests. */
	InArea,
	/** Out at the area's exit, on the map: pick where to go. */
	OnMap,
	/** A chunk of travel is ready to play out (TravelChunk); CommitTravel ends it. */
	Travelling,
	/** A fight is waiting to be played (PendingFight). */
	FightPending,
	/** The caller is playing the fight; FightFinished ends it. */
	InFight,
	/** The campaign is over: the party is gone, the primary doom landed, or the player ended it after the epilogue. */
	Over
};

/** Where a pending fight came from: what happens after it. */
enum class ESimFightSource : uint8
{
	None,
	Travel,
	CampAmbush,
	AreaEvent,
	Wandering,
	Dungeon,
	Npc
};

/** What the party has done at one location of an area. */
struct ADVENTURINGSIM_API FSimLocationState
{
	bool bVisited = false;
	bool bEventDone = false;
	/** The free perception roll for the hidden ways here is done (the first time the party gets here). */
	bool bPerceived = false;
	/** The search-mode roll with advantage is done (once per place). */
	bool bActiveSearched = false;
	bool bWanderDone = false;
};

/** One zone's area as the party has left it. */
struct ADVENTURINGSIM_API FSimZoneState
{
	bool bEntered = false;
	/** Secret zones whose way in the party spotted here, and the ones it walked past (the AI DM may hint at those). */
	TArray<int32> SecretsSpotted;
	TArray<int32> SecretsMissed;
	TArray<FSimLocationState> Locations;
	/** The dungeon: its fights in room order, how many are beaten. */
	TArray<FName> DungeonFights;
	TArray<FString> DungeonRooms;
	int32 DungeonCleared = 0;
	bool bDungeonBuilt = false;
	bool bDungeonDone = false;
	/** Walkable areas: where the party last stood (its cell, and the very point in it), so it comes back there. */
	FIntVector LastCell = FIntVector::NoneValue;
	FSimPos LastPos = FSimPos::Unset();
	/** Hidden links of the zone's layout (trap doors, secret doors, sinkholes): found, given their roll as the party came near, searched for. */
	TArray<int32> LinksFound;
	TArray<int32> LinksRolled;
	TArray<int32> LinksSearched;
};

/** What one step in a walkable area did. */
struct ADVENTURINGSIM_API FSimWalkStep
{
	bool bMoved = false;
	/** Walked into a place's lot (as GoTo): Message says what's there. */
	bool bArrived = false;
	/** Something needs the player: a fight is waiting. Stop walking. */
	bool bStop = false;
	/** A way out the party stepped onto (FSimZoneLayout::Entries), or INDEX_NONE. Hidden ways count once found. */
	int32 Entry = INDEX_NONE;
	/** The step went up or down a link (FSimZoneLayout::Links), or the party dropped through a sinkhole (bFell: it now stands at the sinkhole's far end). */
	int32 Link = INDEX_NONE;
	bool bFell = false;
	/** Hidden links noticed on the way. */
	int32 Found = 0;
	FString Message;
};

/** A played-out chunk of travel: its events and where each sits in the chunk's hours, for the map's crawling token. */
struct ADVENTURINGSIM_API FSimTravelChunk
{
	FSimTravelResult Result;
	/** Hours into the chunk at which each event of Result happens (same order). */
	TArray<double> EventHours;
	/** The plan as it stood when the chunk started: the token's route through Path. */
	FSimTravelPlan StartPlan;
	/** What the party knew before the chunk: the map shows this until the chunk is committed. */
	FSimWorldKnowledge KnowledgeBefore;
	FSimWorldClock ClockBefore;
};

/** A line for the world log (and the AI DM, build step 4): what happened, when, where. */
struct ADVENTURINGSIM_API FSimWorldLogEntry
{
	int32 Day = 1;
	double Hour = 8.0;
	int32 Zone = INDEX_NONE;
	FString Text;
	/** Not for the player: what the party failed to notice. The AI DM reads it; the map screen doesn't show it. */
	bool bHidden = false;
};

struct ADVENTURINGSIM_API FSimWorldCampaign
{
	FSimWorldRules Rules;
	FSimAreaRules AreaRules;
	FSimWorld World;
	FSimWorldKnowledge Knowledge;
	FSimWorldClock Clock;
	ESimCampaignPhase Phase = ESimCampaignPhase::InArea;
	/** Changes the phase, except out of Over: once the campaign is over (a wipe, the primary doom, the end after the epilogue) it stays over. */
	void SetPhase(ESimCampaignPhase NewPhase) { Phase = Phase == ESimCampaignPhase::Over ? Phase : NewPhase; }
	int32 Zone = INDEX_NONE;
	/** The location the party stands at in the area (0 = the exit). */
	int32 Location = 0;
	TMap<int32, FSimArea> Areas;
	TMap<int32, FSimZoneState> ZoneStates;

	FSimTravelPlan Plan;
	FSimTravelChunk Chunk;
	/** Travel interrupted by a fight resumes after it. */
	bool bJourneyPaused = false;

	FName PendingFight;
	ESimFightSource PendingSource = ESimFightSource::None;
	FString PendingText;
	/** The NPC a pending fight is with (a talk gone wrong), for defeat objectives and the history. */
	int32 PendingNpc = INDEX_NONE;

	TArray<FSimWorldLogEntry> Log;
	/** Bumps on every change, so a screen knows to redraw its panels. */
	int32 Revision = 0;

	FSimRng TravelRng;
	FSimRng AreaRng;
	FSimRng RestRng;
	uint64 CampaignSeed = 0;

	/** NPC specs (empty: areas keep their plain NPC names and nobody can be talked to). */
	FSimNpcRules NpcRules;
	/** Every NPC met or placed so far: named ones from the start, the rest as their zone's area is built. */
	TArray<FSimNpc> Npcs;
	/** Story flags set by talks, interactions and finds (quest_missing_folk, found_cult). */
	TArray<FName> StoryFlags;
	/**
	 * The living heroes' backgrounds, for dialogue options that need one. Not saved: the party lives outside the campaign,
	 * so whoever owns it calls SetPartyBackgrounds (SimNpc::PartyBackgrounds) when it forms, loads or changes.
	 */
	TArray<FName> PartyBackgrounds;
	void SetPartyBackgrounds(const TArray<FName>& Backgrounds) { PartyBackgrounds = Backgrounds; }
	/** The party's silver. */
	int32 Coin = 50;
	/** The talk under way: the NPC (index into Npcs) and the node of their tree. */
	int32 TalkNpc = INDEX_NONE;
	FName TalkNode;

	/** Quests (quests.json). Empty: no quests. Set before or after Start. */
	FSimStoryRules StoryRules;
	/** Quests, clues, the typed history and the rewards waiting (SimStory). */
	FSimStory Story;

	/** Who in the party is best at each skill, for perception rolls (SetSenses). */
	FSimPartySenses Senses;
	/** Search mode: walking between places takes twice as long, and each place gets one roll with advantage. */
	bool bSearchMode = false;

	/** Zone layouts (buildings.json). Empty: areas are lists of places, walked between with GoTo. */
	FSimBuildingRules Buildings;
	/** Each visited zone's walkable layout, built with its area. */
	TMap<int32, FSimZoneLayout> Layouts;
	/** Walkable areas: the cell (and level) the party stands on: the cell under PartyPos. */
	FIntVector PartyCell = FIntVector::NoneValue;
	/** Walkable areas, gridless: where the party stands on PartyCell's level, in metres. */
	FSimPos PartyPos = FSimPos::Unset();
	/** How long baking every zone's layout took at the start (seconds), for logs. */
	double BakeSeconds = 0.0;
	/** The zone the party travelled in from: it arrives on that road. */
	int32 CameFrom = INDEX_NONE;
	/** The party's level (the game's; saved with the campaign as partyLevel): campaign progress for zone danger. */
	int32 DangerPartyLevel = 1;

	/** Starts a campaign in a new world: the party in the start zone's area, at its exit. Named NPCs are placed first. */
	bool Start(const FSimWorldRules& InRules, const FSimAreaRules& InAreaRules, const FSimNpcRules& InNpcRules, uint64 Seed, TArray<FString>& OutErrors);
	/** As above, without NPC specs. */
	bool Start(const FSimWorldRules& InRules, const FSimAreaRules& InAreaRules, uint64 Seed, TArray<FString>& OutErrors);
	/**
	 * As above, with walkable areas: every zone is laid out up front (SimZoneLayout, BakeLayouts) and the party walks it
	 * in straight legs (WalkTo, TakeLink).
	 */
	bool Start(const FSimWorldRules& InRules, const FSimAreaRules& InAreaRules, const FSimNpcRules& InNpcRules, const FSimBuildingRules& InBuildings,
		uint64 Seed, TArray<FString>& OutErrors);

	/** The current zone's area (built on first entry). */
	const FSimArea* CurrentArea() const { return Areas.Find(Zone); }
	const FSimZoneState* CurrentZoneState() const { return ZoneStates.Find(Zone); }
	/** The area of a zone, built from the zone's seed the first time it's asked for (at the zone's level of the moment). */
	const FSimArea* AreaOf(int32 ZoneIndex, TArray<FString>& OutErrors);

	// ---- Danger (world.json: distance, warning signs and campaign progress) ----

	/** Sets the party's level; zones' danger follows it the next time the party comes into them. */
	void SetPartyLevel(int32 Level) { DangerPartyLevel = FMath::Max(1, Level); }
	/** Danger campaign progress adds to every zone: the party's level and the primary clock's doom drawing near. */
	int32 ProgressDanger() const;
	/** A zone's danger now: its distance and warning signs (World.Zones' Danger) plus ProgressDanger, capped. */
	int32 ZoneDanger(int32 ZoneIndex) const;
	/** The level a zone's fights are at now (Rules.LevelFor(ZoneDanger)). */
	int32 ZoneLevel(int32 ZoneIndex) const;
	/** Rescales a built area to a level (SimArea::Rescale); for loading a save. False if there's no such area. */
	bool SetAreaLevel(int32 ZoneIndex, int32 Level);

	// ---- Walkable areas ----

	/** Whether areas are walked (Buildings loaded), not lists of places. */
	bool IsWalkable() const { return Buildings.IsLoaded(); }
	/** A zone's layout, built with its area the first time (its NPCs put at their spots). Null without Buildings. */
	const FSimZoneLayout* LayoutOf(int32 ZoneIndex, TArray<FString>& OutErrors);
	const FSimZoneLayout* CurrentLayout() const { return Layouts.Find(Zone); }
	/** Builds every zone's area and layout now (Start does, with Buildings): walking then only reads them. Sets BakeSeconds. */
	bool BakeLayouts(TArray<FString>& OutErrors);
	/** Where an NPC stands in their zone's layout (none if it isn't built). */
	FIntVector NpcCell(int32 NpcIndex) const;
	/** The same, in metres on the zone's ground (the middle of their cell; Unset if the layout isn't built). */
	FSimPos NpcPos(int32 NpcIndex) const;
	/**
	 * Game hours to walk from the party to Point on Level the way SimZoneLayout::FindWalk goes (by the metres and the
	 * ground, links by their cost; search mode doubles it). Negative if there is no way.
	 */
	double PlannedWalkHours(const FSimPos& Point, int32 Level) const;
	/** Game hours to go up or down a link (its climb's cost; search mode doubles it). */
	double LinkHours(int32 LinkIndex) const;
	/**
	 * Walking: straight from where the party stands to Point on its level, if a walker can sweep there
	 * (SimZoneLayout::CanWalk); a longer walk is legs of these (SimZoneLayout::FindWalk). Walking into a place's lot
	 * arrives there as GoTo does (people, events, perception, a wandering fight); hidden links within reach get their
	 * perception roll (one with advantage in search mode); a sinkhole underfoot drops the party to the level below; a way
	 * out underfoot is reported. The time goes by the metres walked (rubble doubles it). It stops early where something
	 * needs the player or the party fell; PartyPos says where.
	 */
	FSimWalkStep WalkTo(const FSimPos& Point);
	/** Up or down the link whose end the party stands at (within SimZoneLayout::LinkReach of its cell's middle). */
	FSimWalkStep TakeLink(int32 LinkIndex);
	/**
	 * Leaves by the way out the party stands on. A road off the map edge goes out onto the world map; a hidden way it has
	 * found (or a secret zone's way back) goes straight through into the other zone, at the matching way.
	 */
	bool LeaveBy(int32 EntryIndex, FString& OutMessage);
	/** Whether the hidden link has been found in the current zone. */
	bool IsLinkFound(int32 LinkIndex) const;
	/** A way out in words, lower case: "the road to X", "the gate to X", "the hidden way to X", "the way back to X". */
	FString DescribeWay(const FSimZoneEntry& Way) const;

	// ---- In an area ----

	/**
	 * Walk to a location of the area. The first visit rolls perception for the hidden ways there, meets its people and
	 * may start its wandering fight. In search mode the walk takes twice as long and the place gets a roll with advantage.
	 */
	bool GoTo(int32 LocationIndex, FString& OutMessage);
	/** Take on the event at the party's location (a party check). A failure may start a fight. */
	bool TakeOnEvent(const FSimUtilityContent& Utility, const TArray<FSimHeroSheet>& Sheets, FSimPartyState& Party, const FSimCampaignRules& PartyRules,
		FString& OutMessage);
	/** At the site location: start (or carry on with) the dungeon, a run of its fights in room order. */
	bool EnterDungeon(const FSimContent& Content, const FSimSiteTemplates& Sites, FString& OutMessage);
	/** Back to the exit and out onto the map. */
	bool LeaveArea(FString& OutMessage);
	/** From the map, back into the zone the party stands at. */
	bool ReturnToArea(FString& OutMessage);
	/**
	 * A long rest: the clock moves to the next morning and the party camps (SimCampaign::Camp). In a settlement's inn or a
	 * camp zone it's safe; elsewhere a wandering fight may come first (CampAmbushPercent).
	 */
	bool LongRest(FSimPartyState& Party, const FSimCampaignRules& PartyRules, FString& OutMessage);
	/** Whether a long rest here is safe (an inn, a fire pit, a shrine). */
	bool IsSafeRest() const;

	// ---- NPCs ----

	/** The NPCs at the party's place, as indices into Npcs. In a walkable area: the ones within TalkReach metres of the party. */
	TArray<int32> NpcsHere() const;
	/** Starts a talk with an NPC here: the first line of their tree, or a greeting. Hostile NPCs won't talk. */
	bool Talk(int32 NpcIndex, FString& OutMessage);
	/** The talk's current node (null when nobody is talking or the NPC has no tree). */
	const FSimDialogueNode* TalkNodeDef() const;
	/** The options of the talk's node the party can pick, as indices into its options. */
	TArray<int32> TalkOptions() const;
	/** Picks an option: pays, rolls its check, applies its effects and moves the talk on. */
	bool ChooseOption(int32 OptionIndex, const FSimUtilityContent& Utility, const TArray<FSimHeroSheet>& Sheets, FSimPartyState& Party,
		const FSimCampaignRules& PartyRules, FString& OutMessage);
	void EndTalk();
	/** Uses an interaction verb on an NPC here (interactions.json): pays, rolls, applies effects. */
	bool Interact(int32 NpcIndex, FName Verb, const FSimUtilityContent& Utility, const TArray<FSimHeroSheet>& Sheets, FSimPartyState& Party,
		const FSimCampaignRules& PartyRules, FString& OutMessage);
	/** Why a verb can't be used on an NPC now (empty: it can). */
	FString VerbBlocked(int32 NpcIndex, FName Verb) const;
	/** The DC a check against an NPC would have now (0: the verb has no check). */
	int32 VerbDC(int32 NpcIndex, FName Verb) const;

	// ---- Travel ----

	/** The trip the party would make to a known zone (empty path and an error if there's no known way). */
	FSimTravelPlan PlanTo(int32 Destination) const;
	/** Sets out from the map: plays the first chunk of the trip (to the first fight, or all the way). */
	bool SetOut(int32 Destination, FString& OutMessage);
	/** Ends a travel chunk once the map has shown it: camps rest the party; then a fight waits, or the party arrives in its destination's area. */
	void CommitTravel(FSimPartyState& Party, const FSimCampaignRules& PartyRules);
	/** Where the token stands this many hours into the current chunk. */
	FSimWorldPoint TokenAt(double ChunkHours) const;
	/** Where the token stands when no chunk is playing: the party's zone. */
	FSimWorldPoint PartyPosition() const;

	// ---- Fights ----

	/** Hands the pending fight to the caller to play. */
	bool TakePendingFight(FName& OutScenario);
	/** Skips the pending fight (debug, AdvWorldSkip): as a win with no cost. */
	void SkipPendingFight();
	/**
	 * The caller's fight is over. A win carries on (the journey resumes, the dungeon's next room); a wipe ends the campaign.
	 * The summary (SimStory::SummarizeFight), when there is one, puts who went down or nearly died in the history.
	 */
	void FightFinished(bool bWon, bool bPartyWiped, const FSimFightSummary* Summary = nullptr);

	/** Debug: put every zone and route on the party's map. */
	void RevealAll();
	/** The fight a source names, for the screen. */
	static const TCHAR* SourceText(ESimFightSource Source);

	/**
	 * Turns search mode on or off. Turning it on searches the place the party stands at (half an hour, a roll with
	 * advantage for its hidden ways), unless it has been searched already.
	 */
	bool SetSearchMode(bool bOn, FString& OutMessage);

	/**
	 * Sets the party's senses (SimArea::Senses). Set them whenever the party changes: the map screen does before each
	 * step. A place reached before they're set rolls its perception as soon as they are.
	 */
	void SetSenses(const FSimPartySenses& InSenses);

	void AddLog(const FString& Text, bool bHidden = false);

	// ---- Story (SimStory: quests, clues, history) ----

	/**
	 * A quest action, as the quest effect does it: offer, start, step:<id>, end:<outcome>, fail, abandon. Roles are bound
	 * when the quest is first offered or started. What happened goes in OutLines. False if nothing changed.
	 */
	bool QuestAction(FName Quest, FName Do, TArray<FString>& OutLines);
	/** The party finds a clue (once). Objectives that need it move on. */
	bool FindClue(FName Clue, TArray<FString>& OutLines);
	/** Gives a reward: coin at once, the rest queued in Story.Rewards for the party and deck code. */
	void GrantReward(const FSimRewardSpec& Reward, FName Quest, const FString& Why, TArray<FString>& OutLines);
	/** Sets a story flag (once): clues that come with it are found, objectives that need it move on. */
	void SetStoryFlag(FName Flag);
	/** Quest text with its {role} slots filled from the quest's bindings ({title} too). */
	FString QuestText(FName Quest, const FString& Text) const;
	/** A role's NPC (index into Npcs) or zone, once the quest is bound. INDEX_NONE if not. An NPC role's zone is their home. */
	int32 RoleNpc(FName Quest, FName Role) const;
	int32 RoleZone(FName Quest, FName Role) const;
	/** How far an objective of the quest's current step is (have of need). True when it's met. */
	bool ObjectiveProgress(const FSimQuestState& State, int32 Index, int32& OutHave, int32& OutNeed) const;
	/** An objective in words: its own text, or one made from its kind and target. */
	FString ObjectiveText(FName Quest, const FSimQuestObjective& Goal) const;
	/** Adds a history event, stamped with the day, hour and zone. */
	void AddStoryEvent(ESimStoryEventType Type, const FString& Text, FName Quest = NAME_None, int32 Npc = INDEX_NONE, int32 Value = 0,
		const TArray<FString>& Heroes = TArray<FString>());

	// ---- Story, step 2: factions, threat clocks, hooks ----

	/** Sets up the story state for a new campaign: reputations at their start, clocks bound and the primary one shown. Start calls it. */
	void StartStory();
	/**
	 * Moves a clock (negative: sets it back; by its full length or more: ends the threat for good). Portents fire as it
	 * passes them, and the doom at the end. False if nothing changed.
	 */
	bool AdvanceClock(FName ClockId, int32 Amount, TArray<FString>& OutLines);
	/** The party learns of a hidden clock. False if it knew already. */
	bool RevealClock(FName ClockId, TArray<FString>& OutLines);
	/** Changes the party's reputation with a faction (-100 to 100). Its members warm or cool by half as much; its rivals lose half. */
	void ChangeReputation(FName Faction, int32 Amount, TArray<FString>& OutLines);
	/** Moves a story hook on a stage (made at stage 1). */
	void AdvanceHook(FName Hook, int32 Amount, TArray<FString>& OutLines);
	/** Clock text with its {role} slots filled. */
	FString ClockText(FName ClockId, const FString& Text) const;
	/** A clock role's NPC or zone (an NPC role's zone is their home). INDEX_NONE if unbound. */
	int32 ClockRoleNpc(FName ClockId, FName Role) const;
	int32 ClockRoleZone(FName ClockId, FName Role) const;
	/** Whether an NPC belongs to a faction (by named id or tag). */
	bool IsFactionMember(FName Faction, const FSimNpc& Npc) const;

	// ---- The campaign's end (Sam, 2026-12-05) ----

	/** Parties below this level may play on after the epilogue. */
	static constexpr int32 ContinueBelowLevel = 20;
	/**
	 * The party ended the primary front: the vow is fulfilled. Records the victory and the epilogue (history, journal),
	 * and leaves the epilogue waiting for the player (EndAfterEpilogue, or ContinueAfterEpilogue below level 20).
	 * AdvanceClock calls it when the primary clock is ended. False if the story has already ended.
	 */
	bool FulfilVow(const FSimClockDef& Def, TArray<FString>& OutLines);
	/**
	 * Personal hooks follow the party (story step 3). Living is who is in the party now (template id, name, background
	 * and its tags). A hook whose hero is gone passes to a living hero who fits it and holds no other open hook, or,
	 * if nobody does, closes: its quest is abandoned and its epilogue line kept for the campaign's epilogue. Call it
	 * when the party changes (a death, a recruit). Returns how many hooks changed hands or closed.
	 */
	int32 UpdateHookHeroes(const TArray<FSimHookHero>& Living, TArray<FString>& OutLines);
	bool IsEpiloguePending() const { return Story.bEpiloguePending; }
	bool CanContinueAfterEpilogue(int32 PartyLevel) const { return Story.bEpiloguePending && PartyLevel < ContinueBelowLevel; }
	/** Plays on after the epilogue: the world stays as it is, other fronts and quests still run. False (with why) if it can't. */
	bool ContinueAfterEpilogue(int32 PartyLevel, FString& OutMessage);
	/** Closes the campaign after the epilogue (the phase becomes Over). False if no epilogue is waiting. */
	bool EndAfterEpilogue(FString& OutMessage);

	/** A check failed by this much or more goes in the history. */
	static constexpr int32 BadFailMargin = 5;

	// ---- Saving (SimSave) ----

	/**
	 * Whether the campaign can be saved now. Not while a chunk of travel or a fight is being played: a save is always
	 * taken between steps, so loading it never lands halfway through one. OutWhy says why not.
	 */
	bool CanSave(FString& OutWhy) const;
	/**
	 * After a load: the hidden links each zone state lists as found are marked found in the zone layouts again (a found
	 * secret door opens its wall), since layouts are rebuilt from the seed. SimSave::ReadCampaign calls it.
	 */
	void RestoreFoundLinks();

	/** Walkable areas: how close (metres, same level) the party must be to talk to someone. */
	static constexpr double TalkReach = 3.5;

private:
	void EnterZone(int32 ZoneIndex);
	/** The party is at a place: logs it, meets its people, rolls perception, may start its wandering fight. */
	void ArriveAt(int32 LocationIndex, bool bMoved, FString& OutMessage);
	/** Makes the NPCs of a zone's freshly built area and puts named NPCs at their places. */
	void PopulateArea(int32 ZoneIndex, const FSimArea& Area);
	/** Applies interaction or dialogue effects; each line goes in OutLines for the message. */
	void ApplyNpcEffects(FSimNpc& Npc, const TArray<FSimNpcEffect>& Effects, FSimPartyState& Party, const FSimCampaignRules& PartyRules,
		TArray<FString>& OutLines);
	/** A party check against an NPC; the hero's name and the margin go in OutLine. */
	bool RollNpcCheck(const FSimNpc& Npc, const FSimNpcCheck& Check, bool bAttitudeCounts, const FSimUtilityContent& Utility,
		const TArray<FSimHeroSheet>& Sheets, FSimPartyState& Party, FString& OutLine);
	/** The night's rest, safe or in the open (an ambush may come). */
	void RestTheNight(FSimPartyState& Party, const FSimCampaignRules& PartyRules, bool bSafe, FString& OutMessage);
	/**
	 * Perception at the party's location: the free roll if it hasn't been made, and with bSearch in search mode, the
	 * roll with advantage. Returns what was found, for the step's message.
	 */
	FString PerceiveHere(bool bSearch);
	/** Hours to walk between two places of an area (doubled in search mode). */
	double WalkHours() const;
	/** Rolls perception for the hidden links near the party (once each; once more with advantage in search mode). */
	FString NoticeLinks(int32& OutFound);
	/** Puts the party in the middle of a cell (a link's end, a way in, a place's door). */
	void PlaceParty(const FIntVector& Cell);
	/** The zone's state remembers where the party stands now (LastCell, LastPos). */
	void RememberSpot();
	/** The party has just come into Cell (PartyCell and PartyPos set): a sinkhole, a place, a way out, links to notice. */
	void EnterCell(FSimZoneLayout& Layout, FSimWalkStep& Step);
	/** Marks a hidden link found in the current zone (state and layout). */
	void FindLink(int32 LinkIndex);
	void PlayChunk();
	/** Story: an event objective happened (talk to, reach, defeat: an NPC or zone index). */
	void StoryNotify(ESimObjectiveKind Kind, int32 Target);
	/** Story: a fight of this scenario was won. */
	void StoryNotifyWin(FName Scenario);
	/** Story: moves quests whose step's objectives are met, and fails those past their deadline. Logs what happened. */
	void UpdateQuests();
	bool BindRoles(const FSimQuestDef& Def, FSimQuestState& State, FString& OutError);
	bool BindRoleList(const TArray<FSimQuestRole>& Roles, FName Owner, TMap<FName, int32>& OutBound, FString& OutError) const;
	/** Story step 2 hooks: a new day (faction turns), a long rest, a fight lost or fled; reveals by clue, flag, rumour or scouting. */
	void StoryNewDay();
	void StoryOnRest();
	void StoryOnFlee();
	void StoryRevealCheck(FName Clue, FName Flag, int32 RumorZone, int32 ScoutZone, TArray<FString>& OutLines);
	void ApplyWorldChanges(const FSimClockDef& Def, const TArray<FSimWorldChange>& Changes, TArray<FString>& OutLines);
	/** NPCs made for a zone's area from index First on take the zone's lasting changes (closed services, prices, mood). */
	void StoryOnPopulate(int32 ZoneIndex, int32 First);
	void EnterStep(const FSimQuestDef& Def, FSimQuestState& State, FName StepId, TArray<FString>& OutLines);
	void EndQuest(const FSimQuestDef& Def, FSimQuestState& State, FName OutcomeId, ESimQuestStatus Status, TArray<FString>& OutLines);
	/** Story: clues found by a careful search of the party's place, by a rumour from this NPC, or with a flag. */
	void StoryOnSearch(TArray<FString>& OutLines);
	void StoryOnRumor(const FSimNpc& Npc, TArray<FString>& OutLines);
	void StoryOnFlag(FName Flag, TArray<FString>& OutLines);
	/** Logs story lines that no message carries. */
	void LogLines(const TArray<FString>& Lines);
	bool bUpdatingQuests = false;
	void SetPending(FName Scenario, ESimFightSource Source, const FString& Text);
	void AdvanceHours(double Hours);
	FSimWorldPoint RoutePoint(int32 RouteIndex, int32 FromZone, double Fraction) const;
};
