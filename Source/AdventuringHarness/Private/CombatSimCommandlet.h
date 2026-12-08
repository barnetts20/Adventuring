// Adventuring - editor-only harness for the sim.

#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "CombatSimCommandlet.generated.h"

/**
 * Batch runner for the headless combat sim.
 *
 *   UnrealEditor-Cmd.exe Adventuring.uproject -run=CombatSim [-Mode=Inspect|Run|Report|Dice] [options] -unattended -nopause -nullrhi -stdout
 *
 * Modes:
 *   Inspect (default)  Load SimData, build a scenario and print the grid and every unit's stats.
 *                      -Scenario=bandit_ambush_l1  -Seed=42  -Party=A
 *   Run                Play a scenario many times with the basic AI on both sides. Logs win rate,
 *                      fight length and HP left, and writes one CSV row per fight to Saved/SimRuns.
 *                      -Scenario=bandit_ambush_l1  -Runs=1000  -Seed=1  -MaxRounds=30
 *                      -Party=A swaps the scenario's heroes for a lineup: A, B (see below), "scenario"
 *                      (as placed, the default) or unit ids joined with '+', taking the party tiles in order.
 *                      -Verbose prints the full combat log of the first fight.
 *                      -NoIntents: enemies ignore their committed intents (A/B against intent-following).
 *                      Also writes units_*.csv: damage dealt and taken, downs and survival per unit.
 *   Report             Runs several scenarios and checks the design doc's draft targets (rounds, win rates,
 *                      HP left, damage-path spread, card turns, reaction prompts). Writes report_*.md with
 *                      those, plus per-hero damage, damage prevented, cards against basic attacks, and
 *                      round-by-round resource and hand curves, healing and control turns.
 *                      -Scenarios=bandit_ambush_l1,bandit_ambush_l5,bandit_ambush_l11,bandit_captain_l1,bandit_captain_l5,bandit_captain_l11,ogre_den_l1
 *                      -Runs=200  -Seed=1  -NoIntents
 *                      -Parties=A,B runs every scenario once per lineup (the default). One hero of each class:
 *                        A = guardian_warrior + mender_cleric + assassin_rogue + evoker_magus
 *                        B = berserker_warrior + zealot_cleric + enchanter_magus + marksman_rogue
 *                      "scenario" in the list adds the scenario's own party (the old four-hero lineup).
 *   Mix                Every one-of-each party: 2 subclasses per class, so 16 parties, each run over the Report's
 *                      scenarios. Writes mix_*.md: a row per party (Standard and Boss win rates, HP left, rounds,
 *                      heroes lost), each subclass against its sibling, and a 2x2 table per pair of classes that shows
 *                      which subclass pairings do better together than apart. Also runs the 8 stacked parties (four of
 *                      one subclass) as a baseline that variety should beat.
 *                      -Scenarios=...  -Runs=100  -Seed=1  -NoIntents
 *   Dice               Roll one die many times and write the distribution to Saved/SimRuns.
 *                      -Runs=10000  -Seed=42  -Sides=20
 */
UCLASS()
class UCombatSimCommandlet : public UCommandlet
{
	GENERATED_BODY()

public:
	UCombatSimCommandlet();

	virtual int32 Main(const FString& Params) override;

private:
	int32 RunInspect(const FString& Params);
	int32 RunFights(const FString& Params);
	int32 RunReport(const FString& Params);
	int32 RunMix(const FString& Params);
	int32 RunDice(const FString& Params);
};
