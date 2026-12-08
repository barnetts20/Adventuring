// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimCampaign.h"
#include "SimSaga.h"

struct FSimWorldCampaign;
struct FSimPartyState;
struct FSimWorldRules;
struct FSimAreaRules;
struct FSimNpcRules;
struct FSimBuildingRules;

/**
 * Save games for the sim, as JSON text (narrative foundations step 1, Sam 2026-12-04).
 *
 * Two kinds of save:
 *  - A campaign save: one run in progress. It keeps the seed and everything play has changed (where the party is, the
 *    clock, what it knows, every NPC as the party has left them, zone states, story flags, the log, the random streams,
 *    and the party itself). The world, its areas and zone layouts are not written: loading starts the campaign again
 *    from the seed (they come out the same) and lays the saved state over it. So a save is small, and a load followed
 *    by the same actions plays out exactly like the run that was saved.
 *  - A profile: what lasts across campaigns. Unlocks, legacy items that can pass down, and the record of every
 *    campaign played (the legends the story generator can call back to). The card pool stays where it already is, in
 *    the deck save (UAdvDeckSaveGame::OwnedCards), which already outlives any one campaign.
 *
 * Plain C++ and text, so the harness tests both and the game module only has to put the text in a save slot.
 */

/** What a campaign save says about itself, without loading the world (save slot lists, and choosing the rules to load with). */
struct ADVENTURINGSIM_API FSimCampaignSaveInfo
{
	int32 Version = 0;
	uint64 Seed = 0;
	/** Zones are walkable layouts (the campaign started with buildings.json). The load needs the building rules then. */
	bool bWalkable = false;
	/** The party's level when it was saved (the game module builds sheets at it). */
	int32 PartyLevel = 1;
	/** Whether a party was saved with it. */
	bool bHasParty = false;
	int32 Day = 1;
	double Hour = 8.0;
	/** The zone the party is in or at, for the slot list. */
	FString ZoneName;
	int32 LivingHeroes = 0;
	/** A generated campaign (story step 4): the generator's seed and story shape. 0: hand-written story content. The loader generates the bible again from these before loading. */
	uint64 SagaSeed = 0;
	FName SagaSpine;
	/** The novelty ledger it was generated against (FSimSagaLedger::FromJson; empty: none). */
	FString SagaLedger;
	/** The heroes it made personal hooks for (FSimSagaOptions::Heroes): regenerating needs the same ones. */
	TArray<FSimHookHero> SagaHeroes;
};

/** One hero as the campaign record keeps them. */
struct ADVENTURINGSIM_API FSimHeroRecord
{
	FName TemplateId;
	FString Name;
	int32 Level = 1;
	bool bDied = false;
	/** The day they died (0: they lived). */
	int32 DiedOnDay = 0;
};

/** How a campaign ended. */
enum class ESimCampaignOutcome : uint8
{
	/** Still being played (a record written mid-run). */
	Ongoing,
	/** The main vow was fulfilled. */
	Won,
	/** The party was wiped out. */
	Wiped,
	/** The primary doom came to pass. */
	Doomed,
	/** The player ended it. */
	Abandoned
};

/** One campaign as the profile remembers it: the legends the next campaigns can call back to. */
struct ADVENTURINGSIM_API FSimCampaignRecord
{
	/** Unique within the profile: the seed and when it started, as hex. */
	FString Id;
	uint64 Seed = 0;
	ESimCampaignOutcome Outcome = ESimCampaignOutcome::Ongoing;
	int32 Days = 0;
	int32 ZonesVisited = 0;
	int32 FightsWon = 0;
	TArray<FSimHeroRecord> Heroes;
	/** Notable deeds in words, oldest first: quests ended, bosses beaten, dungeons cleared, secrets found (from the typed history). */
	TArray<FString> Deeds;
};

/**
 * An item that can pass down to a later campaign (Sam: "possibly pass down legacy equipment items"). No power carries
 * over by itself: what a legacy item does in a new campaign is the reward rules' call when it is handed out.
 */
struct ADVENTURINGSIM_API FSimLegacyItem
{
	/** The item's content id (weapons.json, armor.json, or a story item). */
	FName ItemId;
	/** Its own name, if it earned one ("Hollis's Lantern"). Empty: the content's name. */
	FString Name;
	/** Who carried it, and in which campaign (FSimCampaignRecord::Id). */
	FString Bearer;
	FString CampaignId;
	/** How many campaigns it has passed through. */
	int32 Generation = 1;
	/** A line of its story for the journal. */
	FString Story;
};

/**
 * A party kept when its campaign ended (Sam, 2026-12-05: "if you complete a campaign, the party should be saved"; a
 * later campaign may write a new story for it). Everything a new campaign would need to field the same people:
 * the heroes as they ended (HP, injuries, personality, background, utility decks), their level and their combat decks.
 * Reuse itself comes later; nothing loads these yet.
 */
struct ADVENTURINGSIM_API FSimSavedParty
{
	/** Stays with the party across campaigns: the record id of the campaign it formed in. */
	FString Id;
	/** "Brakka, Wren and Ilsa" (the heroes' names when it was kept). */
	FString Name;
	/** Every campaign it played (FSimCampaignRecord::Id), oldest first. */
	TArray<FString> Campaigns;
	/** How the last of them ended. */
	ESimCampaignOutcome LastOutcome = ESimCampaignOutcome::Ongoing;
	int32 Level = 1;
	FSimPartyState Party;
	/** Hero template id to the combat deck they fought with (card ids, slot 1 first). Missing: the template's default deck. */
	TMap<FName, TArray<FName>> CombatDecks;

	/** Whether anyone is left to take into another campaign. */
	bool CanReuse() const { return Party.CountLiving() > 0; }
};

/** What lasts across campaigns. */
struct ADVENTURINGSIM_API FSimProfile
{
	/** Things unlocked for later campaigns (classes, spines, starting options): free ids, the unlock rules name them. */
	TArray<FName> Unlocks;
	TArray<FSimLegacyItem> Legacy;
	/** Every campaign played, oldest first. */
	TArray<FSimCampaignRecord> History;
	/** Parties kept when their campaigns ended, oldest first. */
	TArray<FSimSavedParty> Parties;
	/** The campaign generator's novelty ledger (the last few campaigns' signatures), so the next one differs. */
	FSimSagaLedger SagaLedger;

	bool IsUnlocked(FName Id) const { return Unlocks.Contains(Id); }
	/** Adds an unlock; false if it was already there. */
	bool Unlock(FName Id);
	/** The record with this id, or null. */
	FSimCampaignRecord* FindRecord(const FString& Id);
	const FSimCampaignRecord* FindRecord(const FString& Id) const;
	/** Adds the record, or replaces the one with the same id (a mid-run record updated, then closed). */
	void SetRecord(const FSimCampaignRecord& Record);
	FSimSavedParty* FindParty(const FString& Id);
	const FSimSavedParty* FindParty(const FString& Id) const;
	/** Adds the party, or replaces the one with the same id (the same people after another campaign). */
	void SetParty(const FSimSavedParty& Party);
};

namespace SimSave
{
	/** The campaign save format's version. Older versions load where the reader knows how; newer ones are refused. */
	constexpr int32 CampaignVersion = 1;
	constexpr int32 ProfileVersion = 1;

	ADVENTURINGSIM_API const TCHAR* ToString(ESimCampaignOutcome Outcome);

	/**
	 * Writes the campaign and the party it carries (null: none) as JSON. False (and OutError) if the campaign can't be
	 * saved now (FSimWorldCampaign::CanSave).
	 */
	ADVENTURINGSIM_API bool WriteCampaign(const FSimWorldCampaign& Campaign, const FSimPartyState* Party, int32 PartyLevel, FString& OutJson,
		FString& OutError);

	/** Reads what a campaign save says about itself. False if it isn't a campaign save this build can read. */
	ADVENTURINGSIM_API bool PeekCampaign(const FString& Json, FSimCampaignSaveInfo& OutInfo, TArray<FString>& OutErrors);

	/**
	 * Loads a campaign save: starts the campaign again from the saved seed with these rules (Buildings must be loaded for
	 * a walkable save), checks the world came out the same, and lays the saved state over it. Set OutCampaign.StoryRules
	 * (quests.json) first, as before FSimWorldCampaign::Start: the start keeps them, and the saved quests are checked against them. OutParty is the saved
	 * party (left empty if none was saved). Every problem goes in OutErrors; false if the save can't be used.
	 */
	ADVENTURINGSIM_API bool ReadCampaign(const FString& Json, const FSimWorldRules& Rules, const FSimAreaRules& AreaRules, const FSimNpcRules& NpcRules,
		const FSimBuildingRules& Buildings, FSimWorldCampaign& OutCampaign, FSimPartyState& OutParty, FSimCampaignSaveInfo& OutInfo,
		TArray<FString>& OutErrors);

	/**
	 * A fingerprint of the generated world (zone names, kinds and routes). A save stores it; a load whose world comes out
	 * different (world.json or areas.json changed since) is refused rather than loaded wrong.
	 */
	ADVENTURINGSIM_API uint32 WorldFingerprint(const FSimWorldCampaign& Campaign);

	/** The campaign so far as a record (outcome Ongoing unless the party is wiped), its fights won and deeds read off the history. */
	ADVENTURINGSIM_API FSimCampaignRecord MakeRecord(const FSimWorldCampaign& Campaign, const FSimPartyState* Party, int32 PartyLevel);
	/**
	 * The party to keep when a campaign ends. PartyId: the id it already has (a reused party keeps its id and adds this
	 * campaign); empty: a new party, named for the campaign it formed in. The campaign's own state (silver, the day) stays behind.
	 */
	ADVENTURINGSIM_API FSimSavedParty MakeSavedParty(const FSimCampaignRecord& Record, const FSimPartyState& Party, int32 PartyLevel,
		const TMap<FName, TArray<FName>>& CombatDecks, const FSimSavedParty* Before = nullptr);

	ADVENTURINGSIM_API void WriteProfile(const FSimProfile& Profile, FString& OutJson);
	/** Reads a profile. Empty text is a new, empty profile. */
	ADVENTURINGSIM_API bool ReadProfile(const FString& Json, FSimProfile& OutProfile, TArray<FString>& OutErrors);
}
