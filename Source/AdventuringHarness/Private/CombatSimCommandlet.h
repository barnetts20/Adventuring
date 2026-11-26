// Adventuring - editor-only harness for the sim.

#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "CombatSimCommandlet.generated.h"

/**
 * Batch runner for the headless combat sim.
 *
 *   UnrealEditor-Cmd.exe Adventuring.uproject -run=CombatSim [-Mode=Inspect|Dice] [options] -unattended -nopause -nullrhi -stdout
 *
 * Modes:
 *   Inspect (default)  Load SimData, build a scenario and print the grid and every unit's stats.
 *                      -Scenario=bandit_ambush_l1  -Seed=42
 *   Run                Play a scenario many times with the basic AI on both sides. Logs win rate,
 *                      fight length and HP left, and writes one CSV row per fight to Saved/SimRuns.
 *                      -Scenario=bandit_ambush_l1  -Runs=1000  -Seed=1  -MaxRounds=30
 *                      -Verbose prints the full combat log of the first fight.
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
	int32 RunDice(const FString& Params);
};
