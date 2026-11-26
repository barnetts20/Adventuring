// Adventuring - editor-only harness for the sim.

#include "CombatSimCommandlet.h"

#include "AdventuringHarnessLog.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimController.h"
#include "SimDebugText.h"
#include "SimFightRunner.h"
#include "SimRng.h"
#include "SimState.h"

namespace
{
	/** Logs a multi-line block one line at a time so each gets a proper log prefix. */
	void LogBlock(const FString& Block)
	{
		TArray<FString> Lines;
		Block.ParseIntoArrayLines(Lines, false);
		for (const FString& Line : Lines)
		{
			UE_LOG(LogAdventuringHarness, Display, TEXT("%s"), *Line);
		}
	}

	/** Loads Project/SimData, logging any problems. */
	bool LoadProjectSimContent(FSimContent& OutContent)
	{
		const FString SimDataDir = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")));
		UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: loading %s"), *SimDataDir);

		TArray<FString> Errors;
		const bool bLoaded = FSimContentLoader::LoadFromDirectory(SimDataDir, OutContent, Errors);
		for (const FString& Error : Errors)
		{
			UE_LOG(LogAdventuringHarness, Error, TEXT("  %s"), *Error);
		}
		return bLoaded;
	}

	bool BuildScenarioOrLog(const FSimContent& Content, const FString& ScenarioName, uint64 Seed, FSimState& OutState)
	{
		TArray<FString> Errors;
		if (FSimScenarioBuilder::Build(Content, FName(*ScenarioName), Seed, OutState, Errors))
		{
			return true;
		}
		for (const FString& Error : Errors)
		{
			UE_LOG(LogAdventuringHarness, Error, TEXT("  %s"), *Error);
		}
		return false;
	}
}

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
	FString Mode = TEXT("Inspect");
	FParse::Value(*Params, TEXT("Mode="), Mode);

	if (Mode.Equals(TEXT("Inspect"), ESearchCase::IgnoreCase))
	{
		return RunInspect(Params);
	}
	if (Mode.Equals(TEXT("Run"), ESearchCase::IgnoreCase))
	{
		return RunFights(Params);
	}
	if (Mode.Equals(TEXT("Dice"), ESearchCase::IgnoreCase))
	{
		return RunDice(Params);
	}

	UE_LOG(LogAdventuringHarness, Error, TEXT("CombatSim: unknown -Mode=%s (expected Inspect, Run or Dice)"), *Mode);
	return 1;
}

int32 UCombatSimCommandlet::RunInspect(const FString& Params)
{
	FString ScenarioName = TEXT("bandit_ambush_l1");
	int64 Seed = 42;
	FParse::Value(*Params, TEXT("Scenario="), ScenarioName);
	FParse::Value(*Params, TEXT("Seed="), Seed);

	FSimContent Content;
	if (!LoadProjectSimContent(Content))
	{
		return 1;
	}

	UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: %d weapons, %d armor, %d classes, %d races, %d units, %d scenarios"),
		Content.Weapons.Num(), Content.Armors.Num(), Content.Classes.Num(), Content.Races.Num(), Content.Units.Num(), Content.Scenarios.Num());

	FSimState State;
	if (!BuildScenarioOrLog(Content, ScenarioName, static_cast<uint64>(Seed), State))
	{
		return 1;
	}

	const FSimScenarioDef* Scenario = Content.FindScenario(FName(*ScenarioName));
	UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: scenario '%s' (%s), seed %lld"),
		*ScenarioName, Scenario ? *Scenario->Name : TEXT(""), Seed);
	LogBlock(SimDebugText::DrawGrid(State));
	LogBlock(SimDebugText::DescribeUnits(State, Content));
	return 0;
}

int32 UCombatSimCommandlet::RunFights(const FString& Params)
{
	FString ScenarioName = TEXT("bandit_ambush_l1");
	int32 Runs = 1000;
	int64 Seed = 1;
	int32 MaxRounds = 30;
	FParse::Value(*Params, TEXT("Scenario="), ScenarioName);
	FParse::Value(*Params, TEXT("Runs="), Runs);
	FParse::Value(*Params, TEXT("Seed="), Seed);
	FParse::Value(*Params, TEXT("MaxRounds="), MaxRounds);
	const bool bVerbose = FParse::Param(*Params, TEXT("Verbose"));

	if (Runs <= 0 || MaxRounds <= 0)
	{
		UE_LOG(LogAdventuringHarness, Error, TEXT("CombatSim: Runs and MaxRounds must be > 0."));
		return 1;
	}

	FSimContent Content;
	if (!LoadProjectSimContent(Content))
	{
		return 1;
	}

	UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: running '%s' x %d (seeds %lld..%lld, max %d rounds)"),
		*ScenarioName, Runs, Seed, Seed + Runs - 1, MaxRounds);

	FSimBasicAI PartyAI;
	FSimBasicAI EnemyAI;
	FSimFightRunner::FOptions Options;
	Options.MaxRounds = MaxRounds;

	int32 PartyWins = 0;
	int32 EnemyWins = 0;
	int32 Timeouts = 0;
	int32 Rejected = 0;
	int64 TotalRounds = 0;
	int64 TotalPartyHPEnd = 0;
	int64 TotalPartyHPStart = 0;
	int64 TotalPartyAlive = 0;
	int64 TotalAttacks = 0;
	int64 TotalHits = 0;
	int64 TotalCrits = 0;
	int64 TotalOpportunity = 0;
	int64 TotalPartyCards = 0;
	int64 TotalEnemyCards = 0;
	int64 TotalPartyTurns = 0;
	int64 TotalPartyTurnsWithCard = 0;
	TArray<int32> RoundHistogram;
	FString FirstRejection;

	FString Csv = TEXT("Seed,Winner,Rounds,TimedOut,PartyHPStart,PartyHPEnd,PartyAlive,EnemyAlive,Attacks,Hits,Crits,OpportunityAttacks,PartyCards,EnemyCards,PartyTurns,PartyTurnsWithCard,Commands,Rejected\n");

	for (int32 Run = 0; Run < Runs; ++Run)
	{
		const uint64 FightSeed = static_cast<uint64>(Seed + Run);
		FSimState State;
		if (!BuildScenarioOrLog(Content, ScenarioName, FightSeed, State))
		{
			return 1;
		}

		Options.bKeepEvents = bVerbose && Run == 0;
		const FSimFightResult Result = FSimFightRunner::Run(State, Content, PartyAI, EnemyAI, Options);

		if (Options.bKeepEvents)
		{
			UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: combat log, seed %llu"), FightSeed);
			for (const FSimEvent& Event : Result.Events)
			{
				const FString Line = SimDebugText::DescribeEvent(State, Event);
				if (!Line.IsEmpty())
				{
					UE_LOG(LogAdventuringHarness, Display, TEXT("  %s"), *Line);
				}
			}
			LogBlock(SimDebugText::DrawGrid(State));
		}

		PartyWins += Result.Winner == ESimTeam::Party ? 1 : 0;
		EnemyWins += Result.Winner == ESimTeam::Enemy ? 1 : 0;
		Timeouts += Result.bTimedOut ? 1 : 0;
		Rejected += Result.RejectedCommands;
		if (FirstRejection.IsEmpty() && !Result.FirstRejection.IsEmpty())
		{
			FirstRejection = FString::Printf(TEXT("seed %llu: %s"), FightSeed, *Result.FirstRejection);
		}
		TotalRounds += Result.Rounds;
		TotalPartyHPStart += Result.PartyHPStart;
		TotalPartyHPEnd += Result.PartyHPEnd;
		TotalPartyAlive += Result.PartyAlive;
		TotalAttacks += Result.Attacks;
		TotalHits += Result.Hits;
		TotalCrits += Result.Crits;
		TotalOpportunity += Result.OpportunityAttacks;
		TotalPartyCards += Result.PartyCardsPlayed;
		TotalEnemyCards += Result.EnemyCardsPlayed;
		TotalPartyTurns += Result.PartyTurns;
		TotalPartyTurnsWithCard += Result.PartyTurnsWithCard;

		if (RoundHistogram.Num() <= Result.Rounds)
		{
			RoundHistogram.SetNumZeroed(Result.Rounds + 1);
		}
		++RoundHistogram[Result.Rounds];

		Csv += FString::Printf(TEXT("%llu,%s,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d\n"),
			FightSeed, SimEnums::ToString(Result.Winner), Result.Rounds, Result.bTimedOut ? 1 : 0,
			Result.PartyHPStart, Result.PartyHPEnd, Result.PartyAlive, Result.EnemyAlive,
			Result.Attacks, Result.Hits, Result.Crits, Result.OpportunityAttacks,
			Result.PartyCardsPlayed, Result.EnemyCardsPlayed, Result.PartyTurns, Result.PartyTurnsWithCard,
			Result.Commands, Result.RejectedCommands);
	}

	const double N = static_cast<double>(Runs);
	UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: party wins %.1f%%, enemy wins %.1f%%, timeouts %d"),
		100.0 * PartyWins / N, 100.0 * EnemyWins / N, Timeouts);
	UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: avg rounds %.2f, avg party HP left %.1f of %.1f (%.0f%%), avg party alive %.2f"),
		TotalRounds / N, TotalPartyHPEnd / N, TotalPartyHPStart / N,
		TotalPartyHPStart > 0 ? 100.0 * TotalPartyHPEnd / TotalPartyHPStart : 0.0, TotalPartyAlive / N);
	UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: attacks/fight %.1f, hit rate %.1f%%, crit rate %.1f%%, opportunity attacks/fight %.2f"),
		TotalAttacks / N,
		TotalAttacks > 0 ? 100.0 * TotalHits / TotalAttacks : 0.0,
		TotalAttacks > 0 ? 100.0 * TotalCrits / TotalAttacks : 0.0,
		TotalOpportunity / N);
	UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: cards/fight party %.1f, enemy %.1f; party turns with a card %.0f%%"),
		TotalPartyCards / N, TotalEnemyCards / N,
		TotalPartyTurns > 0 ? 100.0 * TotalPartyTurnsWithCard / TotalPartyTurns : 0.0);

	FString Histogram;
	for (int32 Rounds = 1; Rounds < RoundHistogram.Num(); ++Rounds)
	{
		if (RoundHistogram[Rounds] > 0)
		{
			Histogram += FString::Printf(TEXT(" %d:%d"), Rounds, RoundHistogram[Rounds]);
		}
	}
	UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: rounds histogram%s"), *Histogram);

	if (Rejected > 0)
	{
		UE_LOG(LogAdventuringHarness, Warning, TEXT("CombatSim: %d AI commands were rejected by the rules. First: %s"), Rejected, *FirstRejection);
	}

	const FString OutDir = FPaths::ProjectSavedDir() / TEXT("SimRuns");
	IFileManager::Get().MakeDirectory(*OutDir, true);
	const FString OutFile = OutDir / FString::Printf(TEXT("run_%s_seed%lld_x%d.csv"), *ScenarioName, Seed, Runs);
	if (!FFileHelper::SaveStringToFile(Csv, *OutFile))
	{
		UE_LOG(LogAdventuringHarness, Error, TEXT("CombatSim: could not write %s"), *OutFile);
		return 1;
	}
	UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: wrote %s"), *FPaths::ConvertRelativePathToFull(OutFile));
	return 0;
}

int32 UCombatSimCommandlet::RunDice(const FString& Params)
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
