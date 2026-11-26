// Adventuring - editor-only harness for the sim.

#include "CombatSimCommandlet.h"

#include "AdventuringHarnessLog.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "SimRng.h"

UCombatSimCommandlet::UCombatSimCommandlet()
{
	IsClient = false;
	IsServer = false;
	IsEditor = true;
	LogToConsole = true;
	ShowErrorCount = true;
}

int32 UCombatSimCommandlet::Main(const FString& Params)
{
	int32 Runs = 10000;
	int64 Seed = 42;
	int32 Sides = 20;
	FParse::Value(*Params, TEXT("Runs="), Runs);
	FParse::Value(*Params, TEXT("Seed="), Seed);
	FParse::Value(*Params, TEXT("Sides="), Sides);

	if (Runs <= 0 || Sides < 2)
	{
		UE_LOG(LogAdventuringHarness, Error, TEXT("CombatSim: Runs must be > 0 and Sides >= 2 (got Runs=%d, Sides=%d)."), Runs, Sides);
		return 1;
	}

	UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: rolling d%d x %d with seed %lld"), Sides, Runs, Seed);

	FSimRng Rng(static_cast<uint64>(Seed));
	TArray<int32> Counts;
	Counts.SetNumZeroed(Sides + 1);

	int64 Total = 0;
	for (int32 Run = 0; Run < Runs; ++Run)
	{
		const int32 Roll = Rng.RollDie(Sides);
		++Counts[Roll];
		Total += Roll;
	}

	const double Mean = static_cast<double>(Total) / Runs;
	const double ExpectedMean = (Sides + 1) * 0.5;
	UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: mean %.3f (expected %.3f)"), Mean, ExpectedMean);

	FString Csv = TEXT("Face,Count,Share\n");
	for (int32 Face = 1; Face <= Sides; ++Face)
	{
		Csv += FString::Printf(TEXT("%d,%d,%.5f\n"), Face, Counts[Face], static_cast<double>(Counts[Face]) / Runs);
	}

	const FString OutDir = FPaths::ProjectSavedDir() / TEXT("SimRuns");
	IFileManager::Get().MakeDirectory(*OutDir, true);
	const FString OutFile = OutDir / FString::Printf(TEXT("dice_d%d_seed%lld.csv"), Sides, Seed);

	if (!FFileHelper::SaveStringToFile(Csv, *OutFile))
	{
		UE_LOG(LogAdventuringHarness, Error, TEXT("CombatSim: could not write %s"), *OutFile);
		return 1;
	}

	UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: wrote %s"), *FPaths::ConvertRelativePathToFull(OutFile));
	return 0;
}
