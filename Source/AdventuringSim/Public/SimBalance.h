// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimCampaign.h"
#include "SimSite.h"

struct FSimContent;
class ISimController;

/**
 * Balance sweeps (Sam, 2026-11-29: "start generating a large set of statistical data to pull from, then balance
 * numerically"). Shuffled parties of every size are drawn from the hero pool, and each one plays fresh single fights
 * (ordinary, elite, boss), an endurance run (fights in a row with camps), and generated sites. The result is a CSV
 * row per party and a markdown summary by party size, role coverage and subclass.
 */
struct ADVENTURINGSIM_API FSimSweepOptions
{
	/** Hero templates parties are drawn from (no duplicates within a party). */
	TArray<FName> Pool;
	TArray<int32> Sizes = { 3, 4, 5, 6 };
	int32 PartiesPerSize = 40;
	int32 Level = 1;
	uint64 Seed = 1;

	/** Fresh single fights against each kind of encounter. Each list is cycled through. */
	TArray<FName> Standard;
	TArray<FName> Elite;
	TArray<FName> Boss;
	int32 FightRuns = 40;

	/** Endurance: up to EnduranceFights in a row (standard, standard, elite), short rests when risky, a camp every CampEvery. */
	int32 EnduranceRuns = 20;
	int32 EnduranceFights = 30;
	int32 CampEvery = 3;

	/** Sites: each template this many times. */
	TArray<FName> SiteTemplates;
	int32 SiteRuns = 20;

	/** Expeditions (SimSite::RunExpedition): chains of ExpeditionSites sites with camps between, over the same templates. 0 = skip. */
	int32 ExpeditionRuns = 0;
	int32 ExpeditionSites = 8;
	int32 ExpeditionDays = 12;
	/** Replace dead heroes with fresh recruits at each camp (hiring in town). */
	bool bExpeditionRecruit = false;

	FSimCampaignRules Rules;
	FSimSiteRunOptions SiteOptions;
	/** Apply the per-encounter tuning in sites.json to fresh fights, sites and expeditions. Endurance runs mix scenarios and keep the base rules. */
	bool bUseEncounterTuning = true;

	/** Role tags for the summary (template id to "Tank", "Healer", ...). Unlisted heroes count as damage. */
	TMap<FName, FName> Roles;
};

struct ADVENTURINGSIM_API FSimSweepParty
{
	TArray<FName> Heroes;
	double StandardWin = 0.0;
	double EliteWin = 0.0;
	double BossWin = 0.0;
	/** Fresh fights that hit the round limit (neither side won), percent. They count as not won. */
	double StandardTimeout = 0.0;
	double EliteTimeout = 0.0;
	double BossTimeout = 0.0;
	/** Endurance: median fights won, and the share that won every fight. */
	double EnduranceMedian = 0.0;
	double EnduranceClear = 0.0;
	double SiteClear = 0.0;
	double SiteWipe = 0.0;
	double SiteHPEnd = 0.0;
	double SiteDeaths = 0.0;
	/** Expeditions: share survived (every site cleared in time), mean sites cleared, mean heroes lost outside the final wipe, mean retreats. */
	double ExpeditionSurvive = 0.0;
	double ExpeditionSites = 0.0;
	double ExpeditionLost = 0.0;
	double ExpeditionRetreats = 0.0;
	/** Expeditions: mean fights fought and avoided, share of fights won, mean short rests and camps inside sites. */
	double ExpeditionFights = 0.0;
	double ExpeditionAvoided = 0.0;
	double ExpeditionFightWin = 0.0;
	double ExpeditionShortRests = 0.0;
	double ExpeditionCamps = 0.0;
	double ExpeditionLongRests = 0.0;
	/** Card attrition: mean exhausted share of a hero's deck at a long rest, hero-days ending at half or worse, fights with a hero under half. */
	double DayEndExhausted = 0.0;
	double DayEndStruggling = 0.0;
	double FightsLowDeck = 0.0;
};

namespace SimBalance
{
	/** The default role tags for today's roster (overworld doc: one tank, one healer, the rest damage or hybrids). */
	ADVENTURINGSIM_API TMap<FName, FName> DefaultRoles();

	/** Draws the parties: for each size, PartiesPerSize distinct random parties (seeded). */
	ADVENTURINGSIM_API TArray<TArray<FName>> DrawParties(const FSimSweepOptions& Options);

	/** Plays every test for one party. */
	ADVENTURINGSIM_API FSimSweepParty Measure(const FSimContent& Content, const FSimUtilityContent& Utility, const FSimSiteTemplates& Sites,
		const FSimSweepOptions& Options, const TArray<FName>& Party, uint64 Seed, ISimController& PartyController, ISimController& EnemyController,
		TArray<FString>& OutErrors);

	/** One CSV row per party, with a header line. */
	ADVENTURINGSIM_API FString ToCsv(const FSimSweepOptions& Options, const TArray<FSimSweepParty>& Parties);

	/** Summary by party size, role coverage, subclass presence and class duplicates, plus the best and worst parties. */
	ADVENTURINGSIM_API FString Summary(const FSimSweepOptions& Options, const TArray<FSimSweepParty>& Parties);
}
