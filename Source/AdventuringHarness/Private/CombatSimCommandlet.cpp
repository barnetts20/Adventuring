// Adventuring - editor-only harness for the sim.

#include "CombatSimCommandlet.h"

#include "AdventuringHarnessLog.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Optional.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimController.h"
#include "SimDebugText.h"
#include "SimFightRunner.h"
#include "SimRng.h"
#include "SimState.h"
#include "SimTypes.h"
#include "Templates/Function.h"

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
	if (Mode.Equals(TEXT("Report"), ESearchCase::IgnoreCase))
	{
		return RunReport(Params);
	}
	if (Mode.Equals(TEXT("Dice"), ESearchCase::IgnoreCase))
	{
		return RunDice(Params);
	}

	UE_LOG(LogAdventuringHarness, Error, TEXT("CombatSim: unknown -Mode=%s (expected Inspect, Run, Report or Dice)"), *Mode);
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

namespace
{
	/** One unit template's totals over a batch (instances of the same name are pooled). */
	struct FCombatSimUnitTotals
	{
		FString Name;
		ESimTeam Team = ESimTeam::Neutral;
		ESimPath Path = ESimPath::None;
		/** Unit-fights: one per instance per fight. */
		int32 Instances = 0;
		int32 Survived = 0;
		int64 DamageDealt = 0;
		int64 DamageTaken = 0;
		int64 Downs = 0;
		int64 Turns = 0;
		int64 Cards = 0;
		int64 BasicAttacks = 0;
		int64 DamagePrevented = 0;
		int64 BlowsTakenForAllies = 0;
		/** Fight length summed per instance, for damage per round. */
		int64 Rounds = 0;
		/** Round-start snapshots summed over instances still standing, and how many instances each round saw. */
		TArray<int64> ResourceSum;
		TArray<int64> HandSum;
		TArray<int32> RoundSamples;

		double DamagePerRound() const { return Rounds > 0 ? static_cast<double>(DamageDealt) / Rounds : 0.0; }
		double PreventedPerRound() const { return Rounds > 0 ? static_cast<double>(DamagePrevented) / Rounds : 0.0; }
		/** Cards played per basic attack: hand pressure. */
		double CardShare() const { return Cards + BasicAttacks > 0 ? 100.0 * Cards / (Cards + BasicAttacks) : 0.0; }
		double AvgAt(const TArray<int64>& Sums, int32 RoundIndex) const
		{
			return RoundSamples.IsValidIndex(RoundIndex) && RoundSamples[RoundIndex] > 0 && Sums.IsValidIndex(RoundIndex)
				? static_cast<double>(Sums[RoundIndex]) / RoundSamples[RoundIndex] : -1.0;
		}

		void AddSnapshots(const FSimUnitFightStats& Stats)
		{
			const int32 Count = FMath::Max(Stats.ResourceByRound.Num(), Stats.HandByRound.Num());
			if (RoundSamples.Num() < Count)
			{
				RoundSamples.SetNumZeroed(Count);
				ResourceSum.SetNumZeroed(Count);
				HandSum.SetNumZeroed(Count);
			}
			for (int32 Index = 0; Index < Count; ++Index)
			{
				++RoundSamples[Index];
				ResourceSum[Index] += Stats.ResourceByRound.IsValidIndex(Index) ? Stats.ResourceByRound[Index] : 0;
				HandSum[Index] += Stats.HandByRound.IsValidIndex(Index) ? Stats.HandByRound[Index] : 0;
			}
		}
	};

	struct FCombatSimBatchOptions
	{
		FString Scenario = TEXT("bandit_ambush_l1");
		int32 Runs = 1000;
		int64 Seed = 1;
		int32 MaxRounds = 30;
		bool bNoIntents = false;
		bool bVerbose = false;
	};

	/** Everything one scenario batch measured. */
	struct FCombatSimBatch
	{
		FString Scenario;
		ESimTier Encounter = ESimTier::Standard;
		int32 Runs = 0;
		int32 PartyWins = 0;
		int32 EnemyWins = 0;
		int32 Timeouts = 0;
		int32 Rejected = 0;
		FString FirstRejection;
		int64 Rounds = 0;
		int64 PartyHPStart = 0;
		int64 PartyHPEnd = 0;
		int64 PartyAlive = 0;
		int64 Attacks = 0;
		int64 Hits = 0;
		int64 Crits = 0;
		int64 Opportunity = 0;
		int64 PartyCards = 0;
		int64 EnemyCards = 0;
		int64 PartyTurns = 0;
		int64 PartyTurnsWithCard = 0;
		int64 PartyPrompts = 0;
		int64 EnemyPrompts = 0;
		int64 ReactionsUsed = 0;
		int64 Intents = 0;
		int64 IntentsKept = 0;
		int64 IntentsRetargeted = 0;
		int64 IntentsFallback = 0;
		int64 IntentsAbandoned = 0;
		TArray<int32> RoundHistogram;
		TArray<FCombatSimUnitTotals> Units;
		FString FightCsv;

		double N() const { return FMath::Max(1, Runs); }
		double WinRate() const { return 100.0 * PartyWins / N(); }
		double AvgRounds() const { return Rounds / N(); }
		double HPLeft() const { return PartyHPStart > 0 ? 100.0 * PartyHPEnd / PartyHPStart : 0.0; }
		double CardTurnShare() const { return PartyTurns > 0 ? 100.0 * PartyTurnsWithCard / PartyTurns : 0.0; }
		double PromptsPerRound() const { return Rounds > 0 ? static_cast<double>(PartyPrompts) / Rounds : 0.0; }

		FCombatSimUnitTotals& FindOrAddUnit(const FSimUnitFightStats& Stats)
		{
			for (FCombatSimUnitTotals& Totals : Units)
			{
				if (Totals.Name == Stats.Name && Totals.Team == Stats.Team)
				{
					return Totals;
				}
			}
			FCombatSimUnitTotals& Added = Units.AddDefaulted_GetRef();
			Added.Name = Stats.Name;
			Added.Team = Stats.Team;
			Added.Path = Stats.Path;
			return Added;
		}
	};

	/** The damage paths the doc wants within 15% of each other (Protective Instinct is the tank path). */
	bool CombatSimIsDamagePath(ESimPath Path)
	{
		return Path == ESimPath::RecklessImpulse || Path == ESimPath::ExploitOpening || Path == ESimPath::SteadyAim;
	}

	/** (max - min) / max of damage per round over the party's damage-path heroes, in percent. Negative if fewer than two. */
	double CombatSimDamagePathSpread(const TArray<const FCombatSimBatch*>& Batches)
	{
		TMap<ESimPath, TPair<int64, int64>> ByPath; // damage, rounds
		for (const FCombatSimBatch* Batch : Batches)
		{
			for (const FCombatSimUnitTotals& Unit : Batch->Units)
			{
				if (Unit.Team == ESimTeam::Party && CombatSimIsDamagePath(Unit.Path))
				{
					TPair<int64, int64>& Sum = ByPath.FindOrAdd(Unit.Path);
					Sum.Key += Unit.DamageDealt;
					Sum.Value += Unit.Rounds;
				}
			}
		}
		if (ByPath.Num() < 2)
		{
			return -1.0;
		}
		double Min = TNumericLimits<double>::Max();
		double Max = 0.0;
		for (const TPair<ESimPath, TPair<int64, int64>>& Pair : ByPath)
		{
			const double PerRound = Pair.Value.Value > 0 ? static_cast<double>(Pair.Value.Key) / Pair.Value.Value : 0.0;
			Min = FMath::Min(Min, PerRound);
			Max = FMath::Max(Max, PerRound);
		}
		return Max > 0.0 ? 100.0 * (Max - Min) / Max : 0.0;
	}

	bool RunCombatSimBatch(const FSimContent& Content, const FCombatSimBatchOptions& Options, FCombatSimBatch& Out)
	{
		Out = FCombatSimBatch();
		Out.Scenario = Options.Scenario;
		if (const FSimScenarioDef* Scenario = Content.FindScenario(FName(*Options.Scenario)))
		{
			Out.Encounter = Scenario->Encounter;
		}

		FSimBasicAI PartyAI;
		FSimBasicAI EnemyAI;
		EnemyAI.bFollowIntents = !Options.bNoIntents;
		FSimFightRunner::FOptions RunOptions;
		RunOptions.MaxRounds = Options.MaxRounds;

		Out.FightCsv = TEXT("Seed,Winner,Rounds,TimedOut,PartyHPStart,PartyHPEnd,PartyAlive,EnemyAlive,Attacks,Hits,Crits,OpportunityAttacks,PartyCards,EnemyCards,PartyTurns,PartyTurnsWithCard,PartyReactionPrompts,EnemyReactionPrompts,ReactionsUsed,Intents,IntentsKept,IntentsRetargeted,IntentsFallback,IntentsAbandoned,Commands,Rejected\n");

		for (int32 Run = 0; Run < Options.Runs; ++Run)
		{
			const uint64 FightSeed = static_cast<uint64>(Options.Seed + Run);
			FSimState State;
			if (!BuildScenarioOrLog(Content, Options.Scenario, FightSeed, State))
			{
				return false;
			}

			RunOptions.bKeepEvents = Options.bVerbose && Run == 0;
			const FSimFightResult Result = FSimFightRunner::Run(State, Content, PartyAI, EnemyAI, RunOptions);

			if (RunOptions.bKeepEvents)
			{
				UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: combat log, %s seed %llu"), *Options.Scenario, FightSeed);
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

			++Out.Runs;
			Out.PartyWins += Result.Winner == ESimTeam::Party ? 1 : 0;
			Out.EnemyWins += Result.Winner == ESimTeam::Enemy ? 1 : 0;
			Out.Timeouts += Result.bTimedOut ? 1 : 0;
			Out.Rejected += Result.RejectedCommands;
			if (Out.FirstRejection.IsEmpty() && !Result.FirstRejection.IsEmpty())
			{
				Out.FirstRejection = FString::Printf(TEXT("seed %llu: %s"), FightSeed, *Result.FirstRejection);
			}
			Out.Rounds += Result.Rounds;
			Out.PartyHPStart += Result.PartyHPStart;
			Out.PartyHPEnd += Result.PartyHPEnd;
			Out.PartyAlive += Result.PartyAlive;
			Out.Attacks += Result.Attacks;
			Out.Hits += Result.Hits;
			Out.Crits += Result.Crits;
			Out.Opportunity += Result.OpportunityAttacks;
			Out.PartyCards += Result.PartyCardsPlayed;
			Out.EnemyCards += Result.EnemyCardsPlayed;
			Out.PartyTurns += Result.PartyTurns;
			Out.PartyTurnsWithCard += Result.PartyTurnsWithCard;
			Out.PartyPrompts += Result.PartyReactionPrompts;
			Out.EnemyPrompts += Result.EnemyReactionPrompts;
			Out.ReactionsUsed += Result.ReactionsUsed;
			Out.Intents += Result.IntentsCommitted;
			Out.IntentsKept += Result.IntentsKept;
			Out.IntentsRetargeted += Result.IntentsRetargeted;
			Out.IntentsFallback += Result.IntentsFallback;
			Out.IntentsAbandoned += Result.IntentsAbandoned;

			if (Out.RoundHistogram.Num() <= Result.Rounds)
			{
				Out.RoundHistogram.SetNumZeroed(Result.Rounds + 1);
			}
			++Out.RoundHistogram[Result.Rounds];

			for (const FSimUnitFightStats& Stats : Result.UnitStats)
			{
				FCombatSimUnitTotals& Totals = Out.FindOrAddUnit(Stats);
				++Totals.Instances;
				Totals.Survived += Stats.bAlive ? 1 : 0;
				Totals.DamageDealt += Stats.DamageDealt;
				Totals.DamageTaken += Stats.DamageTaken;
				Totals.Downs += Stats.Downs;
				Totals.Turns += Stats.Turns;
				Totals.Cards += Stats.CardsPlayed;
				Totals.BasicAttacks += Stats.BasicAttacks;
				Totals.DamagePrevented += Stats.DamagePrevented;
				Totals.BlowsTakenForAllies += Stats.BlowsTakenForAllies;
				Totals.Rounds += Result.Rounds;
				Totals.AddSnapshots(Stats);
			}

			Out.FightCsv += FString::Printf(TEXT("%llu,%s,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d\n"),
				FightSeed, SimEnums::ToString(Result.Winner), Result.Rounds, Result.bTimedOut ? 1 : 0,
				Result.PartyHPStart, Result.PartyHPEnd, Result.PartyAlive, Result.EnemyAlive,
				Result.Attacks, Result.Hits, Result.Crits, Result.OpportunityAttacks,
				Result.PartyCardsPlayed, Result.EnemyCardsPlayed, Result.PartyTurns, Result.PartyTurnsWithCard,
				Result.PartyReactionPrompts, Result.EnemyReactionPrompts, Result.ReactionsUsed,
				Result.IntentsCommitted, Result.IntentsKept, Result.IntentsRetargeted, Result.IntentsFallback, Result.IntentsAbandoned,
				Result.Commands, Result.RejectedCommands);
		}
		return true;
	}

	FString CombatSimUnitCsv(const FCombatSimBatch& Batch)
	{
		// Per unit, then the round-start resource and hand curves (R1..R8 averages over the units still standing).
		constexpr int32 CurveRounds = 8;
		FString Csv = TEXT("Unit,Team,Path,UnitFights,Survived,DamageDealt,DamageTaken,Downs,Turns,Cards,BasicAttacks,DamagePrevented,BlowsTakenForAllies,DamagePerFight,DamagePerRound,PreventedPerRound");
		for (int32 Round = 1; Round <= CurveRounds; ++Round)
		{
			Csv += FString::Printf(TEXT(",ResourceR%d"), Round);
		}
		for (int32 Round = 1; Round <= CurveRounds; ++Round)
		{
			Csv += FString::Printf(TEXT(",HandR%d"), Round);
		}
		Csv += TEXT("\n");
		for (const FCombatSimUnitTotals& Unit : Batch.Units)
		{
			const double Fights = FMath::Max(1, Unit.Instances);
			Csv += FString::Printf(TEXT("\"%s\",%s,%s,%d,%d,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%.2f,%.2f,%.2f"),
				*Unit.Name, SimEnums::ToString(Unit.Team), SimEnums::ToString(Unit.Path), Unit.Instances, Unit.Survived,
				Unit.DamageDealt, Unit.DamageTaken, Unit.Downs, Unit.Turns, Unit.Cards, Unit.BasicAttacks,
				Unit.DamagePrevented, Unit.BlowsTakenForAllies,
				Unit.DamageDealt / Fights, Unit.DamagePerRound(), Unit.PreventedPerRound());
			for (int32 Round = 0; Round < CurveRounds; ++Round)
			{
				const double Value = Unit.AvgAt(Unit.ResourceSum, Round);
				Csv += Value >= 0.0 ? FString::Printf(TEXT(",%.2f"), Value) : FString(TEXT(","));
			}
			for (int32 Round = 0; Round < CurveRounds; ++Round)
			{
				const double Value = Unit.AvgAt(Unit.HandSum, Round);
				Csv += Value >= 0.0 ? FString::Printf(TEXT(",%.2f"), Value) : FString(TEXT(","));
			}
			Csv += TEXT("\n");
		}
		return Csv;
	}

	void LogCombatSimBatch(const FCombatSimBatch& Batch, bool bNoIntents)
	{
		const double N = Batch.N();
		UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: [%s, %s] party wins %.1f%%, enemy wins %.1f%%, timeouts %d"),
			*Batch.Scenario, SimEnums::ToString(Batch.Encounter), Batch.WinRate(), 100.0 * Batch.EnemyWins / N, Batch.Timeouts);
		UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: avg rounds %.2f, avg party HP left %.1f of %.1f (%.0f%%), avg party alive %.2f"),
			Batch.AvgRounds(), Batch.PartyHPEnd / N, Batch.PartyHPStart / N, Batch.HPLeft(), Batch.PartyAlive / N);
		UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: attacks/fight %.1f, hit rate %.1f%%, crit rate %.1f%%, opportunity attacks/fight %.2f"),
			Batch.Attacks / N,
			Batch.Attacks > 0 ? 100.0 * Batch.Hits / Batch.Attacks : 0.0,
			Batch.Attacks > 0 ? 100.0 * Batch.Crits / Batch.Attacks : 0.0,
			Batch.Opportunity / N);
		UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: cards/fight party %.1f, enemy %.1f; party turns with a card %.0f%%"),
			Batch.PartyCards / N, Batch.EnemyCards / N, Batch.CardTurnShare());
		UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: reaction prompts/round party %.2f (target 2 or fewer), enemy %.2f; reactions used/fight %.1f"),
			Batch.PromptsPerRound(), Batch.Rounds > 0 ? static_cast<double>(Batch.EnemyPrompts) / Batch.Rounds : 0.0, Batch.ReactionsUsed / N);

		const int64 Resolved = Batch.IntentsKept + Batch.IntentsRetargeted + Batch.IntentsFallback + Batch.IntentsAbandoned;
		const double IntentDenominator = Resolved > 0 ? static_cast<double>(Resolved) : 1.0;
		UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: enemy intents/fight %.1f%s: kept %.0f%%, retargeted %.0f%%, fallback %.0f%%, abandoned %.0f%%"),
			Batch.Intents / N, bNoIntents ? TEXT(" (ignored, -NoIntents)") : TEXT(""),
			100.0 * Batch.IntentsKept / IntentDenominator, 100.0 * Batch.IntentsRetargeted / IntentDenominator,
			100.0 * Batch.IntentsFallback / IntentDenominator, 100.0 * Batch.IntentsAbandoned / IntentDenominator);

		for (const FCombatSimUnitTotals& Unit : Batch.Units)
		{
			const double Fights = FMath::Max(1, Unit.Instances);
			UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim:   %-22s %-5s %-18s dmg/round %5.2f  prevented/round %5.2f  taken/fight %5.1f  cards %3.0f%% of attacks  survived %3.0f%%"),
				*Unit.Name, SimEnums::ToString(Unit.Team), Unit.Path == ESimPath::None ? TEXT("") : SimEnums::ToString(Unit.Path),
				Unit.DamagePerRound(), Unit.PreventedPerRound(), Unit.DamageTaken / Fights, Unit.CardShare(), 100.0 * Unit.Survived / Fights);
		}
		const TArray<const FCombatSimBatch*> Single = { &Batch };
		const double Spread = CombatSimDamagePathSpread(Single);
		if (Spread >= 0.0)
		{
			UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: damage-path spread %.0f%% (target within 15%%)"), Spread);
		}

		FString Histogram;
		for (int32 Rounds = 1; Rounds < Batch.RoundHistogram.Num(); ++Rounds)
		{
			if (Batch.RoundHistogram[Rounds] > 0)
			{
				Histogram += FString::Printf(TEXT(" %d:%d"), Rounds, Batch.RoundHistogram[Rounds]);
			}
		}
		UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: rounds histogram%s"), *Histogram);

		if (Batch.Rejected > 0)
		{
			UE_LOG(LogAdventuringHarness, Warning, TEXT("CombatSim: %d AI commands were rejected by the rules. First: %s"), Batch.Rejected, *Batch.FirstRejection);
		}
	}

	bool CombatSimSave(const FString& FileName, const FString& Text)
	{
		const FString OutDir = FPaths::ProjectSavedDir() / TEXT("SimRuns");
		IFileManager::Get().MakeDirectory(*OutDir, true);
		const FString OutFile = OutDir / FileName;
		if (!FFileHelper::SaveStringToFile(Text, *OutFile))
		{
			UE_LOG(LogAdventuringHarness, Error, TEXT("CombatSim: could not write %s"), *OutFile);
			return false;
		}
		UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: wrote %s"), *FPaths::ConvertRelativePathToFull(OutFile));
		return true;
	}

	void ParseCombatSimBatchOptions(const FString& Params, FCombatSimBatchOptions& Options)
	{
		FParse::Value(*Params, TEXT("Scenario="), Options.Scenario);
		FParse::Value(*Params, TEXT("Runs="), Options.Runs);
		FParse::Value(*Params, TEXT("Seed="), Options.Seed);
		FParse::Value(*Params, TEXT("MaxRounds="), Options.MaxRounds);
		Options.bVerbose = FParse::Param(*Params, TEXT("Verbose"));
		// A/B switch: enemies still commit intents but ignore them when choosing actions.
		Options.bNoIntents = FParse::Param(*Params, TEXT("NoIntents"));
	}
}

int32 UCombatSimCommandlet::RunFights(const FString& Params)
{
	FCombatSimBatchOptions Options;
	ParseCombatSimBatchOptions(Params, Options);
	if (Options.Runs <= 0 || Options.MaxRounds <= 0)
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
		*Options.Scenario, Options.Runs, Options.Seed, Options.Seed + Options.Runs - 1, Options.MaxRounds);

	FCombatSimBatch Batch;
	if (!RunCombatSimBatch(Content, Options, Batch))
	{
		return 1;
	}
	LogCombatSimBatch(Batch, Options.bNoIntents);

	const FString Suffix = FString::Printf(TEXT("%s_seed%lld_x%d%s"), *Options.Scenario, Options.Seed, Options.Runs,
		Options.bNoIntents ? TEXT("_nointents") : TEXT(""));
	const bool bSaved = CombatSimSave(FString::Printf(TEXT("run_%s.csv"), *Suffix), Batch.FightCsv)
		&& CombatSimSave(FString::Printf(TEXT("units_%s.csv"), *Suffix), CombatSimUnitCsv(Batch));
	return bSaved ? 0 : 1;
}

int32 UCombatSimCommandlet::RunReport(const FString& Params)
{
	FCombatSimBatchOptions Options;
	Options.Runs = 200;
	ParseCombatSimBatchOptions(Params, Options);
	FString ScenarioList = TEXT("bandit_ambush_l1,bandit_ambush_l5,bandit_ambush_l11,bandit_captain_l1,ogre_den_l1");
	FParse::Value(*Params, TEXT("Scenarios="), ScenarioList, false);
	TArray<FString> Scenarios;
	ScenarioList.ParseIntoArray(Scenarios, TEXT(","), true);
	if (Options.Runs <= 0 || Options.MaxRounds <= 0 || Scenarios.Num() == 0)
	{
		UE_LOG(LogAdventuringHarness, Error, TEXT("CombatSim: Report needs Runs > 0, MaxRounds > 0 and at least one scenario."));
		return 1;
	}

	FSimContent Content;
	if (!LoadProjectSimContent(Content))
	{
		return 1;
	}

	TArray<FCombatSimBatch> Batches;
	for (const FString& Scenario : Scenarios)
	{
		Options.Scenario = Scenario.TrimStartAndEnd();
		UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: ---- %s x %d ----"), *Options.Scenario, Options.Runs);
		FCombatSimBatch& Batch = Batches.AddDefaulted_GetRef();
		if (!RunCombatSimBatch(Content, Options, Batch))
		{
			return 1;
		}
		LogCombatSimBatch(Batch, Options.bNoIntents);
	}

	// The doc's draft targets (design doc, Metrics), pooled over the batches of each encounter tier.
	auto Pool = [&Batches](TOptional<ESimTier> Tier)
	{
		TArray<const FCombatSimBatch*> Out;
		for (const FCombatSimBatch& Batch : Batches)
		{
			if (!Tier.IsSet() || Batch.Encounter == Tier.GetValue())
			{
				Out.Add(&Batch);
			}
		}
		return Out;
	};
	auto Sum = [](const TArray<const FCombatSimBatch*>& Pooled, TFunctionRef<int64(const FCombatSimBatch&)> Field)
	{
		int64 Total = 0;
		for (const FCombatSimBatch* Batch : Pooled)
		{
			Total += Field(*Batch);
		}
		return Total;
	};

	struct FTargetRow
	{
		FString Metric;
		FString Target;
		double Value = 0.0;
		double Min = 0.0;
		double Max = 0.0;
		bool bHasData = false;
		FString Unit;
	};
	TArray<FTargetRow> Rows;
	auto AddRow = [&Rows](const TCHAR* Metric, const TCHAR* Target, double Min, double Max, bool bHasData, double Value, const TCHAR* Unit)
	{
		FTargetRow& Row = Rows.AddDefaulted_GetRef();
		Row.Metric = Metric;
		Row.Target = Target;
		Row.Min = Min;
		Row.Max = Max;
		Row.bHasData = bHasData;
		Row.Value = Value;
		Row.Unit = Unit;
	};

	const TArray<const FCombatSimBatch*> Standard = Pool(ESimTier::Standard);
	const TArray<const FCombatSimBatch*> Boss = Pool(ESimTier::Boss);
	const TArray<const FCombatSimBatch*> All = Pool(TOptional<ESimTier>());
	const int64 StandardRuns = Sum(Standard, [](const FCombatSimBatch& B) { return static_cast<int64>(B.Runs); });
	const int64 BossRuns = Sum(Boss, [](const FCombatSimBatch& B) { return static_cast<int64>(B.Runs); });
	const int64 StandardRounds = Sum(Standard, [](const FCombatSimBatch& B) { return B.Rounds; });
	const int64 StandardWins = Sum(Standard, [](const FCombatSimBatch& B) { return static_cast<int64>(B.PartyWins); });
	const int64 BossWins = Sum(Boss, [](const FCombatSimBatch& B) { return static_cast<int64>(B.PartyWins); });
	const int64 StandardHPStart = Sum(Standard, [](const FCombatSimBatch& B) { return B.PartyHPStart; });
	const int64 StandardHPEnd = Sum(Standard, [](const FCombatSimBatch& B) { return B.PartyHPEnd; });
	const int64 AllTurns = Sum(All, [](const FCombatSimBatch& B) { return B.PartyTurns; });
	const int64 AllCardTurns = Sum(All, [](const FCombatSimBatch& B) { return B.PartyTurnsWithCard; });
	const int64 AllRounds = Sum(All, [](const FCombatSimBatch& B) { return B.Rounds; });
	const int64 AllPrompts = Sum(All, [](const FCombatSimBatch& B) { return B.PartyPrompts; });
	const double Spread = CombatSimDamagePathSpread(Standard.Num() > 0 ? Standard : All);

	AddRow(TEXT("Rounds against a Standard group"), TEXT("4 to 6"), 4.0, 6.0, StandardRuns > 0,
		StandardRuns > 0 ? static_cast<double>(StandardRounds) / StandardRuns : 0.0, TEXT(""));
	AddRow(TEXT("Party win rate, Standard"), TEXT("90% or higher"), 90.0, 100.0, StandardRuns > 0,
		StandardRuns > 0 ? 100.0 * StandardWins / StandardRuns : 0.0, TEXT("%"));
	AddRow(TEXT("Party win rate, Boss"), TEXT("60 to 75%"), 60.0, 75.0, BossRuns > 0,
		BossRuns > 0 ? 100.0 * BossWins / BossRuns : 0.0, TEXT("%"));
	AddRow(TEXT("Party HP left after a Standard fight"), TEXT("50 to 70%"), 50.0, 70.0, StandardHPStart > 0,
		StandardHPStart > 0 ? 100.0 * StandardHPEnd / StandardHPStart : 0.0, TEXT("%"));
	AddRow(TEXT("Damage per round spread, damage paths"), TEXT("within 15%"), 0.0, 15.0, Spread >= 0.0, Spread, TEXT("%"));
	AddRow(TEXT("Party turns with a card played"), TEXT("50 to 70%"), 50.0, 70.0, AllTurns > 0,
		AllTurns > 0 ? 100.0 * AllCardTurns / AllTurns : 0.0, TEXT("%"));
	AddRow(TEXT("Party reaction prompts per round"), TEXT("2 or fewer"), 0.0, 2.0, AllRounds > 0,
		AllRounds > 0 ? static_cast<double>(AllPrompts) / AllRounds : 0.0, TEXT(""));

	FString Markdown = FString::Printf(TEXT("# Combat sim report\n\nSeeds %lld..%lld, %d fights per scenario, max %d rounds%s.\n\n"),
		Options.Seed, Options.Seed + Options.Runs - 1, Options.Runs, Options.MaxRounds, Options.bNoIntents ? TEXT(", enemies ignoring intents") : TEXT(""));
	Markdown += TEXT("| Metric | Target | Measured | |\n| --- | --- | --- | --- |\n");
	UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: ---- targets (design doc, Metrics) ----"));
	int32 Misses = 0;
	for (const FTargetRow& Row : Rows)
	{
		const bool bInRange = Row.bHasData && Row.Value >= Row.Min && Row.Value <= Row.Max;
		const TCHAR* Verdict = !Row.bHasData ? TEXT("no data") : (bInRange ? TEXT("ok") : TEXT("MISS"));
		Misses += (Row.bHasData && !bInRange) ? 1 : 0;
		const FString Measured = Row.bHasData ? FString::Printf(TEXT("%.1f%s"), Row.Value, *Row.Unit) : FString(TEXT("-"));
		UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: %-40s %-14s %-10s %s"), *Row.Metric, *Row.Target, *Measured, Verdict);
		Markdown += FString::Printf(TEXT("| %s | %s | %s | %s |\n"), *Row.Metric, *Row.Target, *Measured, Verdict);
	}

	Markdown += TEXT("\n| Scenario | Encounter | Party wins | Rounds | HP left | Card turns | Prompts/round | Intents kept |\n| --- | --- | --- | --- | --- | --- | --- | --- |\n");
	for (const FCombatSimBatch& Batch : Batches)
	{
		const int64 Resolved = Batch.IntentsKept + Batch.IntentsRetargeted + Batch.IntentsFallback + Batch.IntentsAbandoned;
		Markdown += FString::Printf(TEXT("| %s | %s | %.0f%% | %.1f | %.0f%% | %.0f%% | %.2f | %.0f%% |\n"),
			*Batch.Scenario, SimEnums::ToString(Batch.Encounter), Batch.WinRate(), Batch.AvgRounds(), Batch.HPLeft(),
			Batch.CardTurnShare(), Batch.PromptsPerRound(), Resolved > 0 ? 100.0 * Batch.IntentsKept / Resolved : 0.0);
	}

	Markdown += TEXT("\n| Scenario | Unit | Team | Path | Damage/round | Damage/fight | Taken/fight | Survived |\n| --- | --- | --- | --- | --- | --- | --- | --- |\n");
	for (const FCombatSimBatch& Batch : Batches)
	{
		for (const FCombatSimUnitTotals& Unit : Batch.Units)
		{
			const double Fights = FMath::Max(1, Unit.Instances);
			Markdown += FString::Printf(TEXT("| %s | %s | %s | %s | %.2f | %.1f | %.1f | %.0f%% |\n"),
				*Batch.Scenario, *Unit.Name, SimEnums::ToString(Unit.Team), Unit.Path == ESimPath::None ? TEXT("") : SimEnums::ToString(Unit.Path),
				Unit.DamagePerRound(), Unit.DamageDealt / Fights, Unit.DamageTaken / Fights, 100.0 * Unit.Survived / Fights);
		}
	}

	// What the prototype must answer (design doc, Combat prototype): path balance, hand pressure, resource curves.
	Markdown += TEXT("\n## Heroes\n\nDamage per round for the damage paths, damage prevented for the Guardian (Parry and Protective Instinct, before Armor), and cards against basic attacks.\n\n");
	Markdown += TEXT("| Scenario | Hero | Path | Damage/round | Prevented/round | Blows taken for allies/fight | Cards | Basic attacks | Cards share |\n| --- | --- | --- | --- | --- | --- | --- | --- | --- |\n");
	for (const FCombatSimBatch& Batch : Batches)
	{
		for (const FCombatSimUnitTotals& Unit : Batch.Units)
		{
			if (Unit.Team != ESimTeam::Party)
			{
				continue;
			}
			const double Fights = FMath::Max(1, Unit.Instances);
			Markdown += FString::Printf(TEXT("| %s | %s | %s | %.2f | %.2f | %.2f | %.1f | %.1f | %.0f%% |\n"),
				*Batch.Scenario, *Unit.Name, SimEnums::ToString(Unit.Path), Unit.DamagePerRound(), Unit.PreventedPerRound(),
				Unit.BlowsTakenForAllies / Fights, Unit.Cards / Fights, Unit.BasicAttacks / Fights, Unit.CardShare());
		}
	}

	auto CurveTable = [&Batches](const TCHAR* Title, bool bResource)
	{
		constexpr int32 ReportCurveRounds = 6;
		FString Table = FString::Printf(TEXT("\n## %s\n\nAverage at the start of each round, over heroes still standing.\n\n| Scenario | Hero |"), Title);
		FString Rule = TEXT("| --- | --- |");
		for (int32 Round = 1; Round <= ReportCurveRounds; ++Round)
		{
			Table += FString::Printf(TEXT(" R%d |"), Round);
			Rule += TEXT(" --- |");
		}
		Table += TEXT("\n") + Rule + TEXT("\n");
		for (const FCombatSimBatch& Batch : Batches)
		{
			for (const FCombatSimUnitTotals& Unit : Batch.Units)
			{
				if (Unit.Team != ESimTeam::Party)
				{
					continue;
				}
				Table += FString::Printf(TEXT("| %s | %s |"), *Batch.Scenario, *Unit.Name);
				for (int32 Round = 0; Round < ReportCurveRounds; ++Round)
				{
					const double Value = Unit.AvgAt(bResource ? Unit.ResourceSum : Unit.HandSum, Round);
					Table += Value >= 0.0 ? FString::Printf(TEXT(" %.1f |"), Value) : FString(TEXT(" - |"));
				}
				Table += TEXT("\n");
			}
		}
		return Table;
	};
	Markdown += CurveTable(TEXT("Resource curves (Fury, Energy)"), true);
	Markdown += CurveTable(TEXT("Hand size"), false);

	UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: %d of %d targets missed"), Misses, Rows.Num());
	const bool bSaved = CombatSimSave(FString::Printf(TEXT("report_seed%lld_x%d%s.md"), Options.Seed, Options.Runs,
		Options.bNoIntents ? TEXT("_nointents") : TEXT("")), Markdown);
	return bSaved ? 0 : 1;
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
