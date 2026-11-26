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
 *                      -Scenario=bandit_ambush_l1  -Seed=42
 *   Run                Play a scenario many times with the basic AI on both sides. Logs win rate,
 *                      fight length and HP left, and writes one CSV row per fight to Saved/SimRuns.
 *                      -Scenario=bandit_ambush_l1  -Runs=1000  -Seed=1  -MaxRounds=30
 *                      -Verbose prints the full combat log of the first fight.
 *                      -NoIntents: enemies ignore their committed intents (A/B against intent-following).
 *                      Also writes units_*.csv: damage dealt and taken, downs and survival per unit.
 *   Report             Runs several scenarios and checks the design doc's draft targets (rounds, win rates,
 *                      HP left, damage-path spread, card turns, reaction prompts). Writes report_*.md with
 *                      those, plus per-hero damage, damage prevented, cards against basic attacks, and
 *                      round-by-round resource and hand curves.
 *                      -Scenarios=bandit_ambush_l1,bandit_ambush_l5,bandit_ambush_l11,bandit_captain_l1,ogre_den_l1  -Runs=200  -Seed=1  -NoIntents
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
	int32 RunDice(const FString& Params);
};
