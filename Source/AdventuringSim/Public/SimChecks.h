// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimRange.h"
#include "SimAttributes.h"
#include "SimRng.h"
#include "SimTypes.h"

struct FSimContent;
struct FSimHeroState;
struct FSimPartyState;
struct FSimCampaignRules;

/**
 * Skills, checks and the per-class utility decks (overworld design doc, build step 2).
 *
 * One rule covers every non-combat check: d20 + attribute modifier + proficiency (when the hero is trained in the
 * skill) + race bonus, against a DC of about 10 to 25. Utility cards from the hero's daily hand add dice, grant
 * advantage, swap the skill, reroll a failure or pass a check outright. Party checks come in three kinds: one hero
 * acts (the best suited steps up, a trained helper assists for +2), or a group check (half the party must pass).
 *
 * Data lives in SimData/utility.json, loaded by FSimUtilityContent, kept apart from FSimContent so the combat
 * loader and its validation don't change. Every number here is a first-pass placeholder.
 */

/** What a check is for. Utility cards name the kinds they can be played on. */
enum class ESimCheckKind : uint8
{
	Lock,     // a locked door or chest
	Disarm,   // a spotted trap, disarmed
	Obstacle, // climb, jump, squeeze past: also dodging round a spotted trap
	Spot,     // notice a trap or an ambush before it goes off
	Search,   // hidden caches, secret doors
	Stealth,  // sneak past or get the drop on a room (group)
	Social,   // persuade, intimidate, deceive, charm
	Lore,     // shrines, runes, recall
	Survival, // tracks, forage, weather

	Count
};

namespace SimChecks
{
	ADVENTURINGSIM_API const TCHAR* ToString(ESimCheckKind Kind);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimCheckKind& OutKind);
}

struct ADVENTURINGSIM_API FSimSkillDef
{
	FName Id;
	FString Name;
	ESimAttribute Attribute = ESimAttribute::Wits;
};

/** A non-combat card. A card does one thing; the fields that aren't set do nothing. */
struct ADVENTURINGSIM_API FSimUtilityCardDef
{
	FName Id;
	FString Name;
	FString Text;
	/** Checks it can be played on. Empty = any check. */
	TArray<ESimCheckKind> Kinds;
	/** Roll this skill instead of the check's own (Force the Door: Athletics on a lock). None = the check's skill. */
	FName Skill;
	/** Flat bonus and a rolled bonus range (Guidance: 1-4). */
	int32 Bonus = 0;
	FSimRange BonusRange;
	/** Roll twice, keep the better. */
	bool bAdvantage = false;
	/** Passes the check outright if its DC is at most this (Knock: 20). 0 = no. */
	int32 AutoPassMaxDC = 0;
	/** Played after a failed roll: roll again (Tempt Fortune). */
	bool bRerollOnFail = false;
	/** Its bonus counts for every hero in a group check (Shadow Step). */
	bool bWholeParty = false;
	/** Makes noise even on a success: the site may send a wandering fight (Force the Door). */
	bool bNoisy = false;

	bool AppliesTo(ESimCheckKind Kind) const { return Kinds.Num() == 0 || Kinds.Contains(Kind); }
	/** Expected bonus from the card's range and flat bonus, for the card-play choice. */
	double ExpectedBonus() const { return Bonus + BonusRange.Average(); }
};

struct ADVENTURINGSIM_API FSimRaceSkillDef
{
	/** Skills the race is trained in. */
	TArray<FName> Trained;
	/** Flat bonuses by skill (Silver Tongue: +2 Persuasion and Deception). */
	TMap<FName, int32> Bonus;
};

struct ADVENTURINGSIM_API FSimUtilityContent
{
	TMap<FName, FSimSkillDef> Skills;
	TMap<FName, FSimUtilityCardDef> Cards;
	/** Class id to its trained skills. */
	TMap<FName, TArray<FName>> ClassSkills;
	/** Race trait id (races.json "trait") to its skill training and bonuses. */
	TMap<FName, FSimRaceSkillDef> TraitSkills;
	/** Class id to its utility deck (card ids, copies repeated). */
	TMap<FName, TArray<FName>> ClassDecks;

	const FSimSkillDef* FindSkill(FName Id) const { return Skills.Find(Id); }
	const FSimUtilityCardDef* FindCard(FName Id) const { return Cards.Find(Id); }

	/** Reads utility.json. Reports every problem and keeps going past bad entries. */
	static bool LoadFromString(const FString& JsonText, FSimUtilityContent& Out, TArray<FString>& OutErrors);
	/** Reads Directory/utility.json. */
	static bool LoadFromDirectory(const FString& Directory, FSimUtilityContent& Out, TArray<FString>& OutErrors);
	/** Every deck card exists, every skill a card or class names exists, every combat class has a deck. */
	bool Validate(const FSimContent& Content, TArray<FString>& OutErrors) const;
};

/** What a hero brings to checks: final scores, proficiency, training. Built from the hero's template at its level. */
struct ADVENTURINGSIM_API FSimHeroSheet
{
	FName TemplateId;
	FName Class;
	FName Trait;
	int32 Level = 1;
	int32 Proficiency = 2;
	FSimAttributes Attributes;
	TArray<FName> Trained;
	TMap<FName, int32> SkillBonus;

	/** Attribute modifier + proficiency if trained + race bonus. Unknown skill = 0. */
	int32 SkillModifier(const FSimUtilityContent& Utility, FName Skill) const;
	bool IsTrained(FName Skill) const { return Trained.Contains(Skill); }
};

/** One check a site asks of the party. */
struct ADVENTURINGSIM_API FSimCheck
{
	ESimCheckKind Kind = ESimCheckKind::Search;
	/** The skills that can answer it; the hero rolls the best of them. */
	TArray<FName> Skills;
	int32 DC = 15;
	/** Group check: every living hero rolls, at least half must pass. */
	bool bGroup = false;
	/** How much a failure costs, 0 to 2: the AI spends cards more freely on higher stakes. */
	int32 Stakes = 1;
	/** Passive check: no roll, 10 + modifier against the DC, no cards (passive Perception). */
	bool bPassive = false;
};

struct ADVENTURINGSIM_API FSimCheckResult
{
	bool bPassed = false;
	/** Total minus DC for a single check; passes minus needed for a group check. */
	int32 Margin = 0;
	/** The acting hero's index in the party (the first roller for a group check). */
	int32 HeroIndex = INDEX_NONE;
	int32 AssistIndex = INDEX_NONE;
	/** Cards played, as "hero index : card id". */
	TArray<TPair<int32, FName>> CardsPlayed;
	bool bNoisy = false;
};

/** How the AI spends its utility cards. */
struct ADVENTURINGSIM_API FSimCheckPolicy
{
	/** Play nothing when the chance to pass is already at least this. */
	double ConfidentAt = 0.8;
	/** Play a card only if it adds at least this much chance (scaled down by stakes). */
	double MinGain = 0.15;
	/** Spend a reroll after a failure only at or above these stakes. */
	int32 RerollStakes = 1;
};

namespace SimChecks
{
	/** The party's sheets, one per hero, in party order. */
	ADVENTURINGSIM_API bool BuildSheets(const FSimContent& Content, const FSimUtilityContent& Utility, const FSimPartyState& Party,
		int32 Level, TArray<FSimHeroSheet>& OutSheets, TArray<FString>& OutErrors);

	/** Fills each hero's utility deck from its class and deals the day's hand (SimCampaign::StartDay). */
	ADVENTURINGSIM_API void GiveUtilityDecks(const FSimContent& Content, const FSimUtilityContent& Utility, FSimPartyState& Party,
		const FSimCampaignRules& Rules);

	/** Chance that Modifier (+ advantage: the better of two rolls) passes DC (SimFormulas::CheckPercent). */
	ADVENTURINGSIM_API double PassChance(int32 Modifier, int32 DC, bool bAdvantage, double ExtraBonus = 0.0);

	/** The best modifier a hero has for the check (best of its skills; a card's skill swap counted separately). */
	ADVENTURINGSIM_API int32 BestModifier(const FSimUtilityContent& Utility, const FSimHeroSheet& Sheet, const FSimCheck& Check);

	/**
	 * Resolves a check for the party: picks the hero, the helper and the cards, rolls, and moves played cards
	 * from hand to discard. Rolls use Rng; card choice is deterministic.
	 */
	ADVENTURINGSIM_API FSimCheckResult Resolve(const FSimUtilityContent& Utility, const TArray<FSimHeroSheet>& Sheets,
		FSimPartyState& Party, const FSimCheck& Check, const FSimCheckPolicy& Policy, FSimRng& Rng);
}
