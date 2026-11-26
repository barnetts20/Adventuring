// Adventuring - editor-only harness for the sim.

#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "CombatSimCommandlet.generated.h"

/**
 * Batch runner for the headless combat sim.
 *
 *   UnrealEditor-Cmd.exe Adventuring.uproject -run=CombatSim -Runs=10000 -Seed=42 -unattended -nopause -nullrhi -stdout
 *
 * Step 0: rolls dice through FSimRng and writes the distribution, proving the
 * Sim -> Harness -> commandlet -> CSV path end to end. Later steps replace the
 * body with scenario runs (party vs encounter) and per-fight metrics.
 */
UCLASS()
class UCombatSimCommandlet : public UCommandlet
{
	GENERATED_BODY()

public:
	UCombatSimCommandlet();

	virtual int32 Main(const FString& Params) override;
};
