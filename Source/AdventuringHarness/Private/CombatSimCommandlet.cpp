// Adventuring - editor-only harness for the sim.

#include "CombatSimCommandlet.h"

#include "AdventuringHarnessLog.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Optional.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "SimArea.h"
#include "SimCampaign.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimController.h"
#include "SimDebugText.h"
#include "SimFightRunner.h"
#include "SimRng.h"
#include "SimSite.h"
#include "SimTerrainGen.h"
#include "SimBalance.h"
#include "SimState.h"
#include "SimTypes.h"
#include "SimUnit.h"
#include "SimWorld.h"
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

	/**
	 * The Report's default parties, one hero of each class (Warrior, Rogue, Magus, Cleric) so each class
	 * compares straight across. Heroes take the scenario's party spots in order: two front, then two back.
	 */
	const TCHAR* const CombatSimPartyA = TEXT("guardian_warrior+mender_cleric+assassin_rogue+evoker_magus");
	const TCHAR* const CombatSimPartyB = TEXT("berserker_warrior+zealot_cleric+enchanter_magus+marksman_rogue");
	/** The third subclasses (Warlord, Oracle, Trickster) with the Sorcerer, the Magus's third. Not in the default Report. */
	const TCHAR* const CombatSimPartyC = TEXT("warlord_warrior+oracle_cleric+trickster_rogue+wild_sorcerer");

	/** "A", "B", "C", "scenario" (the scenario's own party: empty list) or unit ids joined with '+'. */
	TArray<FName> CombatSimParseParty(const FString& Spec)
	{
		const FString Trimmed = Spec.TrimStartAndEnd();
		FString List = Trimmed;
		if (Trimmed.Equals(TEXT("A"), ESearchCase::IgnoreCase)) { List = CombatSimPartyA; }
		else if (Trimmed.Equals(TEXT("B"), ESearchCase::IgnoreCase)) { List = CombatSimPartyB; }
		else if (Trimmed.Equals(TEXT("C"), ESearchCase::IgnoreCase)) { List = CombatSimPartyC; }
		else if (Trimmed.IsEmpty() || Trimmed.Equals(TEXT("scenario"), ESearchCase::IgnoreCase)) { return TArray<FName>(); }

		TArray<FString> Ids;
		List.ParseIntoArray(Ids, TEXT("+"), true);
		TArray<FName> Party;
		for (const FString& Id : Ids)
		{
			Party.Add(FName(*Id.TrimStartAndEnd()));
		}
		return Party;
	}

	/** Short name for a party in batch labels and file names. */
	FString CombatSimPartyLabel(const FString& Spec)
	{
		const FString Trimmed = Spec.TrimStartAndEnd();
		if (Trimmed.IsEmpty() || Trimmed.Equals(TEXT("scenario"), ESearchCase::IgnoreCase))
		{
			return FString();
		}
		if (Trimmed.Len() == 1)
		{
			return Trimmed.ToUpper();
		}
		return FString::Printf(TEXT("custom%u"), GetTypeHash(Trimmed) % 1000);
	}

	bool BuildScenarioOrLog(const FSimContent& Content, const FString& ScenarioName, uint64 Seed, const TArray<FName>& Party, FSimState& OutState)
	{
		TArray<FString> Errors;
		if (FSimScenarioBuilder::Build(Content, FName(*ScenarioName), Seed, Party, OutState, Errors))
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

namespace
{
	int32 CombatSimRunGauntlet(const FString& Params);
	int32 CombatSimRunSite(const FString& Params);
	int32 CombatSimRunSweep(const FString& Params);
	int32 CombatSimRunWorld(const FString& Params);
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
	if (Mode.Equals(TEXT("Mix"), ESearchCase::IgnoreCase))
	{
		return RunMix(Params);
	}
	if (Mode.Equals(TEXT("Dice"), ESearchCase::IgnoreCase))
	{
		return RunDice(Params);
	}
	if (Mode.Equals(TEXT("Gauntlet"), ESearchCase::IgnoreCase))
	{
		return CombatSimRunGauntlet(Params);
	}
	if (Mode.Equals(TEXT("Site"), ESearchCase::IgnoreCase))
	{
		return CombatSimRunSite(Params);
	}
	if (Mode.Equals(TEXT("Sweep"), ESearchCase::IgnoreCase))
	{
		return CombatSimRunSweep(Params);
	}
	if (Mode.Equals(TEXT("World"), ESearchCase::IgnoreCase))
	{
		return CombatSimRunWorld(Params);
	}
	if (Mode.Equals(TEXT("Terrain"), ESearchCase::IgnoreCase))
	{
		// A generated battlefield as text at 0.5 m a character (-Terrain=wilds|cave|ruin -Seed=N -TerrainWidth= -TerrainHeight= in metres).
		FSimTerrainParams Terrain;
		FString Kind = TEXT("wilds");
		FParse::Value(*Params, TEXT("Terrain="), Kind);
		if (!SimTerrainGen::ParseKind(Kind, Terrain.Kind))
		{
			UE_LOG(LogAdventuringHarness, Error, TEXT("CombatSim: -Terrain=%s (expected wilds, cave or ruin)"), *Kind);
			return 1;
		}
		int64 TerrainSeed = 1;
		FParse::Value(*Params, TEXT("Seed="), TerrainSeed);
		FParse::Value(*Params, TEXT("TerrainWidth="), Terrain.Width);
		FParse::Value(*Params, TEXT("TerrainHeight="), Terrain.Height);
		FSimGrid Grid;
		FString Error;
		if (!SimTerrainGen::Generate(Terrain, static_cast<uint64>(TerrainSeed), Grid, Error))
		{
			UE_LOG(LogAdventuringHarness, Error, TEXT("CombatSim: %s"), *Error);
			return 1;
		}
		UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: %s seed %lld, %.0f x %.0f m, %d walls, %d solids\n%s"), SimTerrainGen::KindName(Terrain.Kind),
			TerrainSeed, Grid.WidthMetres(), Grid.HeightMetres(), Grid.Walls.Num(), Grid.Solids.Num(), *SimDebugText::DrawTerrain(Grid));
		return 0;
	}

	UE_LOG(LogAdventuringHarness, Error, TEXT("CombatSim: unknown -Mode=%s (expected Inspect, Run, Report, Mix, Dice, Gauntlet, Site, Sweep, World or Terrain)"), *Mode);
	return 1;
}

int32 UCombatSimCommandlet::RunInspect(const FString& Params)
{
	FString ScenarioName = TEXT("bandit_ambush_l1");
	int64 Seed = 42;
	FParse::Value(*Params, TEXT("Scenario="), ScenarioName);
	FParse::Value(*Params, TEXT("Seed="), Seed);
	FString PartySpec;
	FParse::Value(*Params, TEXT("Party="), PartySpec, false);

	FSimContent Content;
	if (!LoadProjectSimContent(Content))
	{
		return 1;
	}

	UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: %d weapons, %d armor, %d classes, %d races, %d units, %d scenarios"),
		Content.Weapons.Num(), Content.Armors.Num(), Content.Classes.Num(), Content.Races.Num(), Content.Units.Num(), Content.Scenarios.Num());

	FSimState State;
	if (!BuildScenarioOrLog(Content, ScenarioName, static_cast<uint64>(Seed), CombatSimParseParty(PartySpec), State))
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
		int64 HealingDone = 0;
		/** Healer counters (class roles rework): see FSimUnitFightStats. */
		int64 GuardGiven = 0;
		int64 ForetellsFired = 0;
		int64 DownsPrevented = 0;
		int64 WardingPrayers = 0;
		int64 Redemptions = 0;
		int64 DivineBoosts = 0;
		int64 ControlTurns = 0;
		/** Damage dealt in each unit-fight, for the spread (p10 / p90). */
		TArray<int32> FightDamage;
		int32 DamagePercentile(int32 Percent) const
		{
			if (FightDamage.Num() == 0)
			{
				return 0;
			}
			TArray<int32> Sorted = FightDamage;
			Sorted.Sort();
			return Sorted[FMath::Clamp((Sorted.Num() - 1) * Percent / 100, 0, Sorted.Num() - 1)];
		}
		/** Fight length summed per instance, for damage per round. */
		int64 Rounds = 0;
		/** Round-start snapshots summed over instances still standing, and how many instances each round saw. */
		TArray<int64> ResourceSum;
		TArray<int64> HandSum;
		TArray<int32> RoundSamples;

		double DamagePerRound() const { return Rounds > 0 ? static_cast<double>(DamageDealt) / Rounds : 0.0; }
		double PreventedPerRound() const { return Rounds > 0 ? static_cast<double>(DamagePrevented) / Rounds : 0.0; }
		double HealedPerRound() const { return Rounds > 0 ? static_cast<double>(HealingDone) / Rounds : 0.0; }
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
		/** Party override (FSimScenarioBuilder::Build); empty keeps the scenario's party. */
		TArray<FName> Party;
		FString PartyLabel;
		int32 Runs = 1000;
		int64 Seed = 1;
		int32 MaxRounds = 30;
		bool bNoIntents = false;
		bool bVerbose = false;
		/** -RollDecks: give each hero the creation roll (d20 + Luck per deck slot) before every fight. */
		bool bRollDecks = false;
		/** -DeckProfile=common|uncommon|rare|legendary: test decks at a rarity level (FSimUnitFactory::ApplyDeckProfile). */
		FName DeckProfile;
		/** -Terrain=wilds|cave|ruin: play every fight on a generated map (seeded by the fight seed) instead of the scenario's. */
		bool bTerrain = false;
		FSimTerrainParams Terrain;
	};

	/** Everything one scenario batch measured. */
	struct FCombatSimBatch
	{
		FString Scenario;
		FString PartyLabel;
		/** "scenario" or "scenario [A]". */
		FString Label() const { return PartyLabel.IsEmpty() ? Scenario : FString::Printf(TEXT("%s [%s]"), *Scenario, *PartyLabel); }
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
		/** Party prompts offering, and answered with, each reaction (indexed by ESimReaction). */
		TArray<int64> PromptsByReaction;
		TArray<int64> ChosenByReaction;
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

	/**
	 * The damage paths the doc wants within 15% of each other. Protective Instinct is the tank path,
	 * Answered Prayer the healer and Binding Weave the controller: they're judged on other columns.
	 */
	bool CombatSimIsDamagePath(ESimPath Path)
	{
		return Path == ESimPath::RecklessImpulse || Path == ESimPath::ExploitOpening || Path == ESimPath::SteadyAim
			|| Path == ESimPath::Overchannel || Path == ESimPath::RighteousSmite;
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
		Out.PartyLabel = Options.PartyLabel;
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
			if (!BuildScenarioOrLog(Content, Options.Scenario, FightSeed, Options.Party, State))
			{
				return false;
			}
			if (Options.bTerrain)
			{
				FString TerrainError;
				if (!SimTerrainGen::ApplyToFight(State, Options.Terrain, FightSeed, TerrainError))
				{
					UE_LOG(LogAdventuringHarness, Error, TEXT("CombatSim: %s seed %llu: %s"), *Options.Scenario, FightSeed, *TerrainError);
					return false;
				}
			}
			if (Options.bRollDecks)
			{
				for (FSimUnit& Unit : State.Units)
				{
					if (Unit.bHero)
					{
						FSimRng DeckRng(FightSeed, 7000 + static_cast<uint64>(Unit.Id));
						FSimUnitFactory::RollStartingDeck(Content, Unit, DeckRng);
					}
				}
			}
			if (!Options.DeckProfile.IsNone())
			{
				for (FSimUnit& Unit : State.Units)
				{
					FSimRng DeckRng(FightSeed, 9000 + static_cast<uint64>(Unit.Id));
					if (Unit.bHero && !FSimUnitFactory::ApplyDeckProfile(Content, Unit, Options.DeckProfile, DeckRng))
					{
						UE_LOG(LogAdventuringHarness, Error, TEXT("CombatSim: unknown deck profile '%s'"), *Options.DeckProfile.ToString());
						return false;
					}
				}
			}

			RunOptions.bKeepEvents = Options.bVerbose && Run == 0;
			const FSimFightResult Result = FSimFightRunner::Run(State, Content, PartyAI, EnemyAI, RunOptions);

			if (RunOptions.bKeepEvents)
			{
				UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: combat log, %s seed %llu"), *Out.Label(), FightSeed);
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
			Out.PromptsByReaction.SetNumZeroed(SimReactionKinds);
			Out.ChosenByReaction.SetNumZeroed(SimReactionKinds);
			for (int32 Kind = 0; Kind < SimReactionKinds; ++Kind)
			{
				Out.PromptsByReaction[Kind] += Result.PartyPromptsByReaction.IsValidIndex(Kind) ? Result.PartyPromptsByReaction[Kind] : 0;
				Out.ChosenByReaction[Kind] += Result.PartyChosenByReaction.IsValidIndex(Kind) ? Result.PartyChosenByReaction[Kind] : 0;
			}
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
				Totals.FightDamage.Add(static_cast<int32>(Stats.DamageDealt));
				Totals.DamageTaken += Stats.DamageTaken;
				Totals.Downs += Stats.Downs;
				Totals.Turns += Stats.Turns;
				Totals.Cards += Stats.CardsPlayed;
				Totals.BasicAttacks += Stats.BasicAttacks;
				Totals.DamagePrevented += Stats.DamagePrevented;
				Totals.BlowsTakenForAllies += Stats.BlowsTakenForAllies;
				Totals.HealingDone += Stats.HealingDone;
				Totals.GuardGiven += Stats.GuardGiven;
				Totals.ForetellsFired += Stats.ForetellsFired;
				Totals.DownsPrevented += Stats.DownsPrevented;
				Totals.WardingPrayers += Stats.WardingPrayers;
				Totals.Redemptions += Stats.Redemptions;
				Totals.DivineBoosts += Stats.DivineBoosts;
				Totals.ControlTurns += Stats.ControlTurns;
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
		FString Csv = TEXT("Unit,Team,Path,UnitFights,Survived,DamageDealt,DamageTaken,Downs,Turns,Cards,BasicAttacks,DamagePrevented,BlowsTakenForAllies,HealingDone,ControlTurns,DamagePerFight,DamagePerRound,PreventedPerRound,HealedPerRound");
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
			Csv += FString::Printf(TEXT("\"%s\",%s,%s,%d,%d,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%.2f,%.2f,%.2f,%.2f"),
				*Unit.Name, SimEnums::ToString(Unit.Team), SimEnums::ToString(Unit.Path), Unit.Instances, Unit.Survived,
				Unit.DamageDealt, Unit.DamageTaken, Unit.Downs, Unit.Turns, Unit.Cards, Unit.BasicAttacks,
				Unit.DamagePrevented, Unit.BlowsTakenForAllies, Unit.HealingDone, Unit.ControlTurns,
				Unit.DamageDealt / Fights, Unit.DamagePerRound(), Unit.PreventedPerRound(), Unit.HealedPerRound());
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
			*Batch.Label(), SimEnums::ToString(Batch.Encounter), Batch.WinRate(), 100.0 * Batch.EnemyWins / N, Batch.Timeouts);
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
			UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim:   %-22s %-5s %-18s dmg/round %5.2f  prevented/round %5.2f  healed/round %5.2f  control/fight %4.1f  taken/fight %5.1f  cards %3.0f%% of attacks  survived %3.0f%%"),
				*Unit.Name, SimEnums::ToString(Unit.Team), Unit.Path == ESimPath::None ? TEXT("") : SimEnums::ToString(Unit.Path),
				Unit.DamagePerRound(), Unit.PreventedPerRound(), Unit.HealedPerRound(), Unit.ControlTurns / Fights,
				Unit.DamageTaken / Fights, Unit.CardShare(), 100.0 * Unit.Survived / Fights);
			if (Unit.Path == ESimPath::Redemption || Unit.Path == ESimPath::Forewarn || Unit.Path == ESimPath::RighteousSmite || Unit.Path == ESimPath::WildMagic)
			{
				UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim:     healer per fight: healed %.1f HP, Guard to allies %.1f, foretells %.2f (downs prevented %.2f), Warding Prayers %.2f, redemptions %.2f, Divine Boosts %.2f"),
					Unit.HealingDone / Fights, Unit.GuardGiven / Fights, Unit.ForetellsFired / Fights, Unit.DownsPrevented / Fights,
					Unit.WardingPrayers / Fights, Unit.Redemptions / Fights, Unit.DivineBoosts / Fights);
			}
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
		FString PartySpec;
		if (FParse::Value(*Params, TEXT("Party="), PartySpec, false))
		{
			Options.Party = CombatSimParseParty(PartySpec);
			Options.PartyLabel = CombatSimPartyLabel(PartySpec);
		}
		FParse::Value(*Params, TEXT("Runs="), Options.Runs);
		FParse::Value(*Params, TEXT("Seed="), Options.Seed);
		FParse::Value(*Params, TEXT("MaxRounds="), Options.MaxRounds);
		Options.bVerbose = FParse::Param(*Params, TEXT("Verbose"));
		// A/B switch: enemies still commit intents but ignore them when choosing actions.
		Options.bNoIntents = FParse::Param(*Params, TEXT("NoIntents"));
		Options.bRollDecks = FParse::Param(*Params, TEXT("RollDecks"));
		FString Profile;
		if (FParse::Value(*Params, TEXT("DeckProfile="), Profile))
		{
			Options.DeckProfile = FName(*Profile.ToLower());
		}
		FString TerrainKind;
		if (FParse::Value(*Params, TEXT("Terrain="), TerrainKind) && SimTerrainGen::ParseKind(TerrainKind, Options.Terrain.Kind))
		{
			Options.bTerrain = true;
			FParse::Value(*Params, TEXT("TerrainWidth="), Options.Terrain.Width);
			FParse::Value(*Params, TEXT("TerrainHeight="), Options.Terrain.Height);
		}
	}
}

namespace
{
	/**
	 * Gauntlet: the campaign layer's attrition check (overworld design doc, build step 1). Plays a list of
	 * scenarios in a row with HP, injuries and deaths carried between them (SimCampaign), -Runs times.
	 *   -Party=A                 one lineup (A, B, C or ids joined with '+')
	 *   -Scenarios=a,b,c         fights in order (default: ambush, ambush, ogre, ambush, captain at level 1)
	 *   -Runs=200 -Seed=1        each run is its own campaign seed
	 *   -NoRest                  no short rests between fights (default: one after each fight, 2 a day)
	 *   -CampEvery=N             camp after every N fights (default 0 = never)
	 *   -CarryMana               Mana carries between fights instead of starting full
	 *   -EnemyHP=100             campaign encounter difficulty: enemies' max HP in percent
	 *   -NoAfterBattle           no after-battle prayers (Clerics' free healing after a won fight)
	 *   -PrayerCards=3           0 hand, 1 hand + discard, 2 whole deck, 3 reveal (FSimCampaignRules::AfterBattleCardSource)
	 *   -PrayerStacking=1        several Clerics: 1 the leader prays and the others assist, 0 each prays
	 *   -RestWhenRisky           short rest only when the party is below -RestBelow=75 percent HP or a hero below 50 percent
	 *   -MaxFights=N             endurance: N fights cycling through the scenarios, until the party wipes
	 *   -NoExhaust               played cards don't exhaust (they do by default, until the next camp)
	 *   -Supplies=10
	 *   -PartySize=N             encounter budget: regular enemies scaled to N heroes, Elite and Boss fixed (default: the
	 *                            party's own size; scenarios are tuned for 4, and bigger parties get spawn spots added)
	 *   -Out=Dir/name.md         write the report there (relative to Saved) instead of Saved/SimRuns
	 * Writes gauntlet_<party>_seed<seed>_x<runs>.md to Saved/SimRuns.
	 */
	int32 CombatSimRunGauntlet(const FString& Params)
	{
		FString PartySpec = TEXT("A");
		FParse::Value(*Params, TEXT("Party="), PartySpec);
		FString ScenarioList = TEXT("bandit_ambush_l1,bandit_ambush_l1,ogre_den_l1,bandit_ambush_l1,bandit_captain_l1");
		FParse::Value(*Params, TEXT("Scenarios="), ScenarioList, false);
		int32 Runs = 200;
		FParse::Value(*Params, TEXT("Runs="), Runs);
		int64 Seed = 1;
		FParse::Value(*Params, TEXT("Seed="), Seed);

		FSimGauntletOptions Options;
		Options.Party = CombatSimParseParty(PartySpec);
		TArray<FString> ScenarioNames;
		ScenarioList.ParseIntoArray(ScenarioNames, TEXT(","), true);
		for (const FString& Name : ScenarioNames)
		{
			Options.Scenarios.Add(FName(*Name.TrimStartAndEnd()));
		}
		Options.bShortRestBetween = !FParse::Param(*Params, TEXT("NoRest"));
		FParse::Value(*Params, TEXT("CampEvery="), Options.CampEvery);
		FParse::Value(*Params, TEXT("Supplies="), Options.Supplies);
		const bool bCarryMana = FParse::Param(*Params, TEXT("CarryMana"));
		FParse::Value(*Params, TEXT("EnemyHP="), Options.Rules.EnemyHPPercent);
		FParse::Value(*Params, TEXT("EnemiesRemoved="), Options.Rules.EnemiesRemoved);
		Options.Rules.bAfterBattleHealing = !FParse::Param(*Params, TEXT("NoAfterBattle"));
		FParse::Value(*Params, TEXT("PrayerCards="), Options.Rules.AfterBattleCardSource);
		FParse::Value(*Params, TEXT("PrayerStacking="), Options.Rules.AfterBattleStacking);
		Options.RestPolicy = FParse::Param(*Params, TEXT("RestWhenRisky")) ? 1 : 0;
		FParse::Value(*Params, TEXT("RestBelow="), Options.RestBelowPercent);
		FParse::Value(*Params, TEXT("MaxFights="), Options.MaxFights);
		FString Profile;
		if (FParse::Value(*Params, TEXT("DeckProfile="), Profile))
		{
			Options.DeckProfile = FName(*Profile.ToLower());
		}
		Options.Rules.bExhaustCards = !FParse::Param(*Params, TEXT("NoExhaust"));
		FParse::Value(*Params, TEXT("PartySize="), Options.Rules.PartySize);
		if (Options.Rules.PartySize <= 0)
		{
			Options.Rules.PartySize = Options.Party.Num();
		}
		FString OutPath;
		FParse::Value(*Params, TEXT("Out="), OutPath, false);
		if (!OutPath.IsEmpty() && FPaths::GetExtension(OutPath).IsEmpty())
		{
			OutPath += TEXT(".md");
		}
		if (bCarryMana)
		{
			Options.Rules.CarriedResources.Add(FName(TEXT("Mana")));
		}
		if (Options.Party.Num() == 0 || Options.Scenarios.Num() == 0 || Runs <= 0)
		{
			UE_LOG(LogAdventuringHarness, Error, TEXT("CombatSim: Gauntlet needs a party, scenarios and Runs > 0."));
			return 1;
		}

		FSimContent Content;
		if (!LoadProjectSimContent(Content))
		{
			return 1;
		}

		const int32 Count = Options.MaxFights > 0 ? Options.MaxFights : Options.Scenarios.Num();
		TArray<int32> FightsWonPerRun;
		TArray<int32> FirstDeathPerRun;
		TArray<int32> Reached, Won, Timeouts, Downs, Deaths, HeroesIn, RestShort, RestCamp;
		TArray<double> HPStartPct, HPEndPct, RecoveryPct, ExhaustedIn, CardsExhausted;
		RecoveryPct.Init(0.0, Count);
		ExhaustedIn.Init(0.0, Count);
		CardsExhausted.Init(0.0, Count);
		for (TArray<int32>* A : { &Reached, &Won, &Timeouts, &Downs, &Deaths, &HeroesIn, &RestShort, &RestCamp }) { A->Init(0, Count); }
		HPStartPct.Init(0.0, Count);
		HPEndPct.Init(0.0, Count);
		int32 Cleared = 0;
		int64 HeroesLost = 0;
		int64 FightsPlayed = 0;
		int64 HealedHP = 0, GuardGiven = 0, ForetellsFired = 0, DownsPrevented = 0, WardingPrayers = 0, Redemptions = 0, DivineBoosts = 0, TotalDowns = 0;
		int64 InjuriesLeft = 0;

		FSimBasicAI PartyAI;
		FSimBasicAI EnemyAI;
		for (int32 Run = 0; Run < Runs; ++Run)
		{
			Options.Seed = static_cast<uint64>(Seed + Run);
			const FSimGauntletResult Result = SimCampaign::RunGauntlet(Content, Options, PartyAI, EnemyAI);
			for (const FString& Error : Result.Errors)
			{
				UE_LOG(LogAdventuringHarness, Error, TEXT("  %s"), *Error);
			}
			if (!Result.Errors.IsEmpty())
			{
				return 1;
			}
			for (int32 Index = 0; Index < Result.Fights.Num(); ++Index)
			{
				const FSimGauntletFight& Fight = Result.Fights[Index];
				++Reached[Index];
				Won[Index] += Fight.Winner == ESimTeam::Party ? 1 : 0;
				Timeouts[Index] += Fight.Winner == ESimTeam::Neutral ? 1 : 0;
				Downs[Index] += Fight.Downed;
				Deaths[Index] += Fight.Died;
				HeroesIn[Index] += Fight.HeroesIn;
				RestShort[Index] += Fight.RestAfter == 1 ? 1 : 0;
				RestCamp[Index] += Fight.RestAfter == 2 ? 1 : 0;
				const double Max = FMath::Max(1, Fight.PartyMaxHP);
				HPStartPct[Index] += 100.0 * Fight.PartyHPStart / Max;
				HPEndPct[Index] += 100.0 * Fight.PartyHPEnd / Max;
				RecoveryPct[Index] += 100.0 * Fight.RecoveryHP / Max;
				ExhaustedIn[Index] += Fight.ExhaustedIn;
				CardsExhausted[Index] += static_cast<double>(Fight.CardsExhausted) / FMath::Max(1, Fight.HeroesIn);
				++FightsPlayed;
				HealedHP += Fight.HealedHP;
				GuardGiven += Fight.GuardGiven;
				ForetellsFired += Fight.ForetellsFired;
				DownsPrevented += Fight.DownsPrevented;
				WardingPrayers += Fight.WardingPrayers;
				Redemptions += Fight.Redemptions;
				DivineBoosts += Fight.DivineBoosts;
				TotalDowns += Fight.Downed;
			}
			FightsWonPerRun.Add(Result.FightsWon);
			FirstDeathPerRun.Add(Result.FirstDeathFight > 0 ? Result.FirstDeathFight - 1 : Count);
			const bool bClear = !Result.bWiped && Result.Fights.Num() == Count && Result.Fights.Last().Winner == ESimTeam::Party;
			Cleared += bClear ? 1 : 0;
			for (const FSimHeroState& Hero : Result.FinalParty.Heroes)
			{
				HeroesLost += Hero.bDead ? 1 : 0;
				InjuriesLeft += Hero.bDead ? 0 : Hero.Injuries;
			}
		}

		const FString PartyLabel = CombatSimPartyLabel(PartySpec);
		FString Text = FString::Printf(TEXT("# Gauntlet: party %s, %d runs from seed %lld\n\n"), *PartyLabel, Runs, Seed);
		{
			TArray<FString> Ids;
			for (const FName Id : Options.Party) { Ids.Add(Id.ToString()); }
			TArray<FString> Names;
			for (const FName Id : Options.Scenarios) { Names.Add(Id.ToString()); }
			Text += FString::Printf(TEXT("Party: %s. Scenarios: %s.\n\n"), *FString::Join(Ids, TEXT(", ")), *FString::Join(Names, TEXT(", ")));
		}
		Text += FString::Printf(TEXT("Party size %d: regular enemies x %d/4, rounded; Elite and Boss units fixed.\n\n"),
			Options.Rules.PartySize, Options.Rules.PartySize);
		Text += FString::Printf(TEXT("Enemy HP %d%%, %d regular enemies removed. After-battle prayers %s. Card exhaustion %s.\n\n"),
			Options.Rules.EnemyHPPercent, Options.Rules.EnemiesRemoved, Options.Rules.bAfterBattleHealing ? TEXT("on") : TEXT("off"),
			Options.Rules.bExhaustCards ? TEXT("on (short rest restores 1-4)") : TEXT("off"));
		Text += FString::Printf(TEXT("Rests: %s%s. Mana %s. Supplies %d.\n\n"),
			Options.bShortRestBetween ? TEXT("a short rest after each fight (2 a day)") : TEXT("none between fights"),
			Options.CampEvery > 0 ? *FString::Printf(TEXT(", camp every %d fights"), Options.CampEvery) : TEXT(""),
			bCarryMana ? TEXT("carries between fights") : TEXT("starts full every fight"), Options.Supplies);
		Text += FString::Printf(TEXT("Rest policy: %s.\n\n"), Options.RestPolicy == 1
			? *FString::Printf(TEXT("short rest only when the party is below %d%% HP or a hero below %d%%"), Options.RestBelowPercent, Options.HeroRestBelowPercent)
			: TEXT("short rest after every fight while the day allows"));
		{
			auto Describe = [Runs](TArray<int32> Values)
			{
				Values.Sort();
				double Sum = 0.0;
				for (const int32 V : Values) { Sum += V; }
				auto At = [&Values](double Q) { return Values[FMath::Clamp(static_cast<int32>(Q * (Values.Num() - 1) + 0.5), 0, Values.Num() - 1)]; };
				return FString::Printf(TEXT("mean %.1f, median %d, 10th percentile %d, 90th percentile %d"), Sum / FMath::Max(1, Runs), At(0.5), At(0.1), At(0.9));
			};
			Text += FString::Printf(TEXT("Fights won before the run ends: %s.\n\n"), *Describe(FightsWonPerRun));
			Text += FString::Printf(TEXT("Fights won before the first hero dies: %s.\n\n"), *Describe(FirstDeathPerRun));
		}
		Text += FString::Printf(TEXT("Cleared all %d fights: **%.1f%%**. Heroes lost per run: %.2f. Injuries left on survivors per run: %.2f.\n\n"),
			Count, 100.0 * Cleared / Runs, static_cast<double>(HeroesLost) / Runs, static_cast<double>(InjuriesLeft) / Runs);
		{
			const double F = static_cast<double>(FMath::Max<int64>(1, FightsPlayed));
			Text += FString::Printf(TEXT("Healers per fight played: healed %.1f HP, Guard given to allies %.1f, foretells fired %.2f (downs prevented %.2f), Warding Prayers %.2f, redemptions %.2f, Divine Boosts %.2f; heroes downed %.2f.\n\n"),
				HealedHP / F, GuardGiven / F, ForetellsFired / F, DownsPrevented / F, WardingPrayers / F, Redemptions / F, DivineBoosts / F, TotalDowns / F);
		}
		Text += TEXT("| # | Scenario | Reached % | Won % of reached | Timeouts % | Heroes in | HP in % | HP out % | Prayers % | Exhausted in | Exhausted by fight | Downs | Deaths | Rest after |\n");
		Text += TEXT("| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |\n");
		for (int32 Index = 0; Index < Count; ++Index)
		{
			const int32 N = FMath::Max(1, Reached[Index]);
			Text += FString::Printf(TEXT("| %d | %s | %.1f | %.1f | %.1f | %.2f | %.1f | %.1f | %.1f | %.1f | %.1f | %.2f | %.2f | %s |\n"), Index + 1,
				*Options.Scenarios[Index % Options.Scenarios.Num()].ToString(), 100.0 * Reached[Index] / Runs, 100.0 * Won[Index] / N, 100.0 * Timeouts[Index] / N,
				static_cast<double>(HeroesIn[Index]) / N, HPStartPct[Index] / N, HPEndPct[Index] / N, RecoveryPct[Index] / N,
				ExhaustedIn[Index] / N, CardsExhausted[Index] / N,
				static_cast<double>(Downs[Index]) / N, static_cast<double>(Deaths[Index]) / N,
				RestCamp[Index] > 0 ? TEXT("camp") : (RestShort[Index] > 0 ? *FString::Printf(TEXT("short %.0f%%"), 100.0 * RestShort[Index] / N) : TEXT("-")));
		}
		UE_LOG(LogAdventuringHarness, Display, TEXT("%s"), *Text);

		const FString FileName = FString::Printf(TEXT("gauntlet_%s_seed%lld_x%d%s%s%s%s%s%s%s%s.md"), *PartyLabel, Seed, Runs,
			Options.Rules.EnemiesRemoved != 1 || Options.Rules.EnemyHPPercent != 80 ? *FString::Printf(TEXT("_removed%d_hp%d"), Options.Rules.EnemiesRemoved, Options.Rules.EnemyHPPercent) : TEXT(""),
			Options.MaxFights > 0 ? *FString::Printf(TEXT("_endurance%d"), Options.MaxFights) : TEXT(""),
			Options.RestPolicy == 1 ? TEXT("_restrisky") : TEXT(""),
			TEXT(""),
			Options.Rules.bAfterBattleHealing ? (Options.Rules.bExhaustCards ? TEXT("") : TEXT("_noexhaust")) : (Options.Rules.bExhaustCards ? TEXT("_noprayers") : TEXT("_noprayers_noexhaust")),
			Options.bShortRestBetween ? TEXT("") : TEXT("_norest"),
			Options.CampEvery > 0 ? *FString::Printf(TEXT("_camp%d"), Options.CampEvery) : TEXT(""),
			bCarryMana ? TEXT("_carrymana") : TEXT(""));
		if (!OutPath.IsEmpty())
		{
			const FString OutFile = FPaths::ProjectSavedDir() / OutPath;
			IFileManager::Get().MakeDirectory(*FPaths::GetPath(OutFile), true);
			if (!FFileHelper::SaveStringToFile(Text, *OutFile))
			{
				UE_LOG(LogAdventuringHarness, Error, TEXT("CombatSim: could not write %s"), *OutFile);
				return 1;
			}
			UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: wrote %s"), *FPaths::ConvertRelativePathToFull(OutFile));
			return 0;
		}
		return CombatSimSave(FileName, Text) ? 0 : 1;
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

	UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: running '%s'%s x %d (seeds %lld..%lld, max %d rounds)"),
		*Options.Scenario, Options.PartyLabel.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(" with party %s"), *Options.PartyLabel), Options.Runs, Options.Seed, Options.Seed + Options.Runs - 1, Options.MaxRounds);

	FCombatSimBatch Batch;
	if (!RunCombatSimBatch(Content, Options, Batch))
	{
		return 1;
	}
	LogCombatSimBatch(Batch, Options.bNoIntents);

	const FString Suffix = FString::Printf(TEXT("%s%s_seed%lld_x%d%s"), *Options.Scenario,
		Options.PartyLabel.IsEmpty() ? TEXT("") : *FString::Printf(TEXT("_party%s"), *Options.PartyLabel), Options.Seed, Options.Runs,
		*(FString(Options.bNoIntents ? TEXT("_nointents") : TEXT("")) + (Options.bRollDecks ? TEXT("_rolled") : TEXT(""))
			+ (Options.DeckProfile.IsNone() ? FString() : TEXT("_deck") + Options.DeckProfile.ToString())));
	const bool bSaved = CombatSimSave(FString::Printf(TEXT("run_%s.csv"), *Suffix), Batch.FightCsv)
		&& CombatSimSave(FString::Printf(TEXT("units_%s.csv"), *Suffix), CombatSimUnitCsv(Batch));
	return bSaved ? 0 : 1;
}

int32 UCombatSimCommandlet::RunReport(const FString& Params)
{
	FCombatSimBatchOptions Options;
	Options.Runs = 200;
	ParseCombatSimBatchOptions(Params, Options);
	FString ScenarioList = TEXT("bandit_ambush_l1,bandit_ambush_l5,bandit_ambush_l11,bandit_captain_l1,bandit_captain_l5,bandit_captain_l11,ogre_den_l1");
	FParse::Value(*Params, TEXT("Scenarios="), ScenarioList, false);
	TArray<FString> Scenarios;
	ScenarioList.ParseIntoArray(Scenarios, TEXT(","), true);
	// Parties: comma-separated, each "A", "B", "scenario" or unit ids joined with '+'. Every scenario runs once per party.
	FString PartyList = TEXT("A,B");
	FParse::Value(*Params, TEXT("Parties="), PartyList, false);
	TArray<FString> Parties;
	PartyList.ParseIntoArray(Parties, TEXT(","), true);
	if (Parties.Num() == 0)
	{
		Parties.Add(TEXT("scenario"));
	}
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
	FString PartyNotes;
	for (const FString& PartySpec : Parties)
	{
		Options.Party = CombatSimParseParty(PartySpec);
		Options.PartyLabel = CombatSimPartyLabel(PartySpec);
		FString Members;
		for (const FName Member : Options.Party)
		{
			Members += (Members.IsEmpty() ? TEXT("") : TEXT(", ")) + Member.ToString();
		}
		PartyNotes += FString::Printf(TEXT("%s%s = %s"), PartyNotes.IsEmpty() ? TEXT("") : TEXT("; "),
			Options.PartyLabel.IsEmpty() ? TEXT("scenario party") : *FString::Printf(TEXT("party %s"), *Options.PartyLabel),
			Members.IsEmpty() ? TEXT("as placed in scenarios.json") : *Members);

		for (const FString& Scenario : Scenarios)
		{
			Options.Scenario = Scenario.TrimStartAndEnd();
			FCombatSimBatch& Batch = Batches.AddDefaulted_GetRef();
			Batch.Scenario = Options.Scenario;
			Batch.PartyLabel = Options.PartyLabel;
			UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: ---- %s x %d ----"), *Batch.Label(), Options.Runs);
			if (!RunCombatSimBatch(Content, Options, Batch))
			{
				return 1;
			}
			LogCombatSimBatch(Batch, Options.bNoIntents);
		}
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

	// Keep the header to 4 lines: RunAll.ps1 copies the target table from line 5 on.
	FString Markdown = FString::Printf(TEXT("# Combat sim report\n\nSeeds %lld..%lld, %d fights per scenario and party, max %d rounds%s. %s.\n\n"),
		Options.Seed, Options.Seed + Options.Runs - 1, Options.Runs, Options.MaxRounds, Options.bNoIntents ? TEXT(", enemies ignoring intents") : TEXT(""), *PartyNotes);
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
			*Batch.Label(), SimEnums::ToString(Batch.Encounter), Batch.WinRate(), Batch.AvgRounds(), Batch.HPLeft(),
			Batch.CardTurnShare(), Batch.PromptsPerRound(), Resolved > 0 ? 100.0 * Batch.IntentsKept / Resolved : 0.0);
	}

	// Which reactions make up the party's prompts. A prompt offering two reactions counts for both.
	Markdown += TEXT("\n## Reaction prompts\n\nParty prompts per round by reaction, and how often the AI took the reaction when offered.\n\n| Scenario | Reaction | Prompts/round | Taken |\n| --- | --- | --- | --- |\n");
	for (const FCombatSimBatch& Batch : Batches)
	{
		for (int32 Kind = 0; Kind < Batch.PromptsByReaction.Num(); ++Kind)
		{
			const int64 Offered = Batch.PromptsByReaction[Kind];
			if (Offered <= 0)
			{
				continue;
			}
			const int64 Chosen = Batch.ChosenByReaction.IsValidIndex(Kind) ? Batch.ChosenByReaction[Kind] : 0;
			Markdown += FString::Printf(TEXT("| %s | %s | %.2f | %.0f%% |\n"), *Batch.Label(),
				SimEnums::ToString(static_cast<ESimReaction>(Kind)),
				Batch.Rounds > 0 ? static_cast<double>(Offered) / Batch.Rounds : 0.0, 100.0 * Chosen / Offered);
		}
	}

	Markdown += TEXT("\n## Units\n\n| Scenario | Unit | Team | Path | Damage/round | Damage/fight | Damage/fight p10 | Damage/fight p90 | Taken/fight | Survived |\n| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |\n");
	for (const FCombatSimBatch& Batch : Batches)
	{
		for (const FCombatSimUnitTotals& Unit : Batch.Units)
		{
			const double Fights = FMath::Max(1, Unit.Instances);
			Markdown += FString::Printf(TEXT("| %s | %s | %s | %s | %.2f | %.1f | %d | %d | %.1f | %.0f%% |\n"),
				*Batch.Label(), *Unit.Name, SimEnums::ToString(Unit.Team), Unit.Path == ESimPath::None ? TEXT("") : SimEnums::ToString(Unit.Path),
				Unit.DamagePerRound(), Unit.DamageDealt / Fights, Unit.DamagePercentile(10), Unit.DamagePercentile(90),
				Unit.DamageTaken / Fights, 100.0 * Unit.Survived / Fights);
		}
	}

	// What the prototype must answer (design doc, Combat prototype): path balance, hand pressure, resource curves.
	Markdown += TEXT("\n## Heroes\n\nDamage per round for the damage paths, damage prevented (Parry, Protective Instinct, Warding Prayer, before Armor), healing for the Clerics, enemy turns started under the hero's control statuses, and cards against basic attacks.\n\n");
	Markdown += TEXT("| Scenario | Hero | Path | Damage/round | Prevented/round | Healed/round | Control turns/fight | Blows taken for allies/fight | Cards | Basic attacks | Cards share |\n| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |\n");
	for (const FCombatSimBatch& Batch : Batches)
	{
		for (const FCombatSimUnitTotals& Unit : Batch.Units)
		{
			if (Unit.Team != ESimTeam::Party)
			{
				continue;
			}
			const double Fights = FMath::Max(1, Unit.Instances);
			Markdown += FString::Printf(TEXT("| %s | %s | %s | %.2f | %.2f | %.2f | %.1f | %.2f | %.1f | %.1f | %.0f%% |\n"),
				*Batch.Label(), *Unit.Name, SimEnums::ToString(Unit.Path), Unit.DamagePerRound(), Unit.PreventedPerRound(),
				Unit.HealedPerRound(), Unit.ControlTurns / Fights, Unit.BlowsTakenForAllies / Fights, Unit.Cards / Fights, Unit.BasicAttacks / Fights, Unit.CardShare());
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
				Table += FString::Printf(TEXT("| %s | %s |"), *Batch.Label(), *Unit.Name);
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
	Markdown += CurveTable(TEXT("Resource curves (Fury, Energy, Mana, Faith)"), true);
	Markdown += CurveTable(TEXT("Hand size"), false);

	UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: %d of %d targets missed"), Misses, Rows.Num());
	const bool bSaved = CombatSimSave(FString::Printf(TEXT("report_seed%lld_x%d%s.md"), Options.Seed, Options.Runs,
		*(FString(Options.bNoIntents ? TEXT("_nointents") : TEXT("")) + (Options.bRollDecks ? TEXT("_rolled") : TEXT(""))
			+ (Options.DeckProfile.IsNone() ? FString() : TEXT("_deck") + Options.DeckProfile.ToString()))), Markdown);
	return bSaved ? 0 : 1;
}

int32 UCombatSimCommandlet::RunMix(const FString& Params)
{
	FCombatSimBatchOptions Options;
	Options.Runs = 100;
	ParseCombatSimBatchOptions(Params, Options);
	// The Report set plus the specialist scenarios (archers only ranged attacks or a Leap reach, undead that resist weapons), which a party of one kind should find hard.
	FString ScenarioList = TEXT("bandit_ambush_l1,bandit_ambush_l5,bandit_ambush_l11,bandit_captain_l1,bandit_captain_l5,bandit_captain_l11,ogre_den_l1,")
		TEXT("watchtower_l5,watchtower_l11,crypt_l5,crypt_l11");
	FParse::Value(*Params, TEXT("Scenarios="), ScenarioList, false);
	TArray<FString> Scenarios;
	ScenarioList.ParseIntoArray(Scenarios, TEXT(","), true);
	for (FString& Scenario : Scenarios)
	{
		Scenario = Scenario.TrimStartAndEnd();
	}
	if (Options.Runs <= 0 || Options.MaxRounds <= 0 || Scenarios.Num() == 0)
	{
		UE_LOG(LogAdventuringHarness, Error, TEXT("CombatSim: Mix needs Runs > 0, MaxRounds > 0 and at least one scenario."));
		return 1;
	}

	FSimContent Content;
	if (!LoadProjectSimContent(Content))
	{
		return 1;
	}

	// Party order is the slot order on the scenario's party spots: Warrior and Cleric in front, Rogue and Magus behind.
	struct FMixClass
	{
		const TCHAR* Class;
		const TCHAR* Units[2];
		const TCHAR* Short[2];
	};
	FMixClass Classes[] = {
		{ TEXT("Warrior"), { TEXT("guardian_warrior"), TEXT("berserker_warrior") }, { TEXT("Grd"), TEXT("Brs") } },
		{ TEXT("Cleric"), { TEXT("mender_cleric"), TEXT("zealot_cleric") }, { TEXT("Mnd"), TEXT("Zlt") } },
		{ TEXT("Rogue"), { TEXT("assassin_rogue"), TEXT("marksman_rogue") }, { TEXT("Asn"), TEXT("Mrk") } },
		{ TEXT("Magus"), { TEXT("evoker_magus"), TEXT("enchanter_magus") }, { TEXT("Evk"), TEXT("Enc") } },
	};
	// -Magus=sorcerer: the Sorcerer (its own class, but a back-row caster) takes the Enchanter's place in the mix.
	FString MagusOption;
	if (FParse::Value(*Params, TEXT("Magus="), MagusOption) && MagusOption.Equals(TEXT("sorcerer"), ESearchCase::IgnoreCase))
	{
		Classes[3].Units[1] = TEXT("wild_sorcerer");
		Classes[3].Short[1] = TEXT("Src");
	}
	// -Warrior=warlord, -Cleric=oracle, -Rogue=trickster: a third subclass takes the second one's place in the mix.
	struct FMixThird
	{
		const TCHAR* Option;
		const TCHAR* Value;
		int32 Class;
		const TCHAR* Unit;
		const TCHAR* Short;
	};
	const FMixThird Thirds[] = {
		{ TEXT("Warrior="), TEXT("warlord"), 0, TEXT("warlord_warrior"), TEXT("Wld") },
		{ TEXT("Cleric="), TEXT("oracle"), 1, TEXT("oracle_cleric"), TEXT("Orc") },
		{ TEXT("Rogue="), TEXT("trickster"), 2, TEXT("trickster_rogue"), TEXT("Trk") },
	};
	for (const FMixThird& Third : Thirds)
	{
		FString Value;
		if (FParse::Value(*Params, Third.Option, Value) && Value.Equals(Third.Value, ESearchCase::IgnoreCase))
		{
			Classes[Third.Class].Units[1] = Third.Unit;
			Classes[Third.Class].Short[1] = Third.Short;
		}
	}
	constexpr int32 NumClasses = UE_ARRAY_COUNT(Classes);
	constexpr int32 NumParties = 1 << NumClasses;

	struct FMixParty
	{
		int32 Mask = 0; // bit c set: the second subclass of class c
		FString Label;
		int64 StdRuns = 0, StdWins = 0, StdRounds = 0, StdHPStart = 0, StdHPEnd = 0, StdAlive = 0;
		int64 BossRuns = 0, BossWins = 0, BossRounds = 0, BossAlive = 0;
		TArray<double> HeroDamagePerRound; // per class slot, over every scenario
		TArray<double> ScenarioWin; // per scenario, in the order of Scenarios
		/** Every scenario counts the same, whatever its encounter. */
		double Overall() const
		{
			double Total = 0.0;
			for (const double Win : ScenarioWin)
			{
				Total += Win;
			}
			return ScenarioWin.Num() > 0 ? Total / ScenarioWin.Num() : 0.0;
		}
		double StdWin() const { return StdRuns > 0 ? 100.0 * StdWins / StdRuns : 0.0; }
		double BossWin() const { return BossRuns > 0 ? 100.0 * BossWins / BossRuns : 0.0; }
		double StdHP() const { return StdHPStart > 0 ? 100.0 * StdHPEnd / StdHPStart : 0.0; }
		double StdLen() const { return StdRuns > 0 ? static_cast<double>(StdRounds) / StdRuns : 0.0; }
		double BossLen() const { return BossRuns > 0 ? static_cast<double>(BossRounds) / BossRuns : 0.0; }
		double Lost() const
		{
			const int64 Runs = StdRuns + BossRuns;
			return Runs > 0 ? 4.0 - static_cast<double>(StdAlive + BossAlive) / Runs : 0.0;
		}
	};
	TArray<FMixParty> Parties;
	// Stacked baselines: four heroes of one subclass. Variety should beat these (design doc, Class fantasy and synergies).
	TArray<FMixParty> Stacked;
	constexpr int32 NumStacked = NumClasses * 2;
	// Fourth front-liner: for each mixed party, the Rogue (slot 2) or the Magus (slot 3) swapped for the subclass of the
	// Warrior (class 0) or the Cleric (class 1) that the party doesn't hold. Swap index = back slot * 2 + front class.
	constexpr int32 NumSwapKinds = 4;
	TArray<FMixParty> Swapped;
	const bool bSwaps = !FParse::Param(*Params, TEXT("NoSwaps"));
	const int32 NumSwaps = bSwaps ? NumParties * NumSwapKinds : 0;

	for (int32 Index = 0; Index < NumParties + NumStacked + NumSwaps; ++Index)
	{
		const bool bStacked = Index >= NumParties && Index < NumParties + NumStacked;
		const bool bSwap = Index >= NumParties + NumStacked;
		const int32 SwapBase = bSwap ? (Index - NumParties - NumStacked) / NumSwapKinds : 0;
		const int32 SwapKind = bSwap ? (Index - NumParties - NumStacked) % NumSwapKinds : 0;
		const int32 SwapSlot = 2 + SwapKind / 2;
		const int32 SwapClass = SwapKind % 2;
		const int32 Mask = bStacked ? -1 : (bSwap ? SwapBase : Index);
		FMixParty& Party = bStacked ? Stacked.AddDefaulted_GetRef() : (bSwap ? Swapped.AddDefaulted_GetRef() : Parties.AddDefaulted_GetRef());
		Party.Mask = Mask;
		Options.Party.Reset();
		TArray<FString> Names;
		FString SwapNote;
		for (int32 Class = 0; Class < NumClasses; ++Class)
		{
			const int32 StackClass = (Index - NumParties) / 2;
			int32 SlotClass = bStacked ? StackClass : Class;
			int32 Pick = bStacked ? (Index - NumParties) % 2 : (Mask >> Class) & 1;
			if (bSwap && Class == SwapSlot)
			{
				SwapNote = FString::Printf(TEXT(" (%s for %s)"), Classes[SwapClass].Short[1 - ((Mask >> SwapClass) & 1)], Classes[Class].Short[Pick]);
				SlotClass = SwapClass;
				Pick = 1 - ((Mask >> SwapClass) & 1);
			}
			Options.Party.Add(FName(Classes[SlotClass].Units[Pick]));
			Names.Add(Classes[SlotClass].Short[Pick]);
		}
		Party.Label = bStacked ? FString::Printf(TEXT("4x %s"), *Names[0]) : FString::Join(Names, TEXT("+")) + SwapNote;
		Options.PartyLabel = Party.Label;
		Party.HeroDamagePerRound.Init(0.0, NumClasses);
		TArray<int64> HeroDamage, HeroRounds;
		HeroDamage.Init(0, NumClasses);
		HeroRounds.Init(0, NumClasses);

		for (const FString& Scenario : Scenarios)
		{
			Options.Scenario = Scenario.TrimStartAndEnd();
			FCombatSimBatch Batch;
			Batch.Scenario = Options.Scenario;
			Batch.PartyLabel = Options.PartyLabel;
			if (!RunCombatSimBatch(Content, Options, Batch))
			{
				return 1;
			}
			Party.ScenarioWin.Add(Batch.WinRate());
			const bool bBoss = Batch.Encounter == ESimTier::Boss;
			(bBoss ? Party.BossRuns : Party.StdRuns) += Batch.Runs;
			(bBoss ? Party.BossWins : Party.StdWins) += Batch.PartyWins;
			(bBoss ? Party.BossRounds : Party.StdRounds) += Batch.Rounds;
			(bBoss ? Party.BossAlive : Party.StdAlive) += Batch.PartyAlive;
			if (!bBoss)
			{
				Party.StdHPStart += Batch.PartyHPStart;
				Party.StdHPEnd += Batch.PartyHPEnd;
			}
			for (const FCombatSimUnitTotals& Unit : Batch.Units)
			{
				if (Unit.Team != ESimTeam::Party)
				{
					continue;
				}
				for (int32 Class = 0; Class < NumClasses; ++Class)
				{
					const FSimUnitTemplate* Template = Content.Units.Find(Options.Party[Class]);
					if (Template && Template->Name == Unit.Name)
					{
						HeroDamage[Class] += Unit.DamageDealt;
						HeroRounds[Class] += Unit.Rounds;
					}
				}
			}
		}
		for (int32 Class = 0; Class < NumClasses; ++Class)
		{
			Party.HeroDamagePerRound[Class] = HeroRounds[Class] > 0 ? static_cast<double>(HeroDamage[Class]) / HeroRounds[Class] : 0.0;
		}
		UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: %-16s Standard %5.1f%% (HP left %4.1f%%)  Boss %5.1f%%  overall %5.1f%%  heroes lost/fight %.2f"),
			*Party.Label, Party.StdWin(), Party.StdHP(), Party.BossWin(), Party.Overall(), Party.Lost());
	}

	auto Mean = [&Parties](TFunctionRef<bool(const FMixParty&)> Filter, TFunctionRef<double(const FMixParty&)> Field)
	{
		double Total = 0.0;
		int32 Count = 0;
		for (const FMixParty& Party : Parties)
		{
			if (Filter(Party))
			{
				Total += Field(Party);
				++Count;
			}
		}
		return Count > 0 ? Total / Count : 0.0;
	};
	auto All = [](const FMixParty&) { return true; };

	FString Markdown = FString::Printf(TEXT("# Combat sim mix report\n\nAll %d one-of-each parties (Warrior, Cleric, Rogue, Magus), seeds %lld..%lld, %d fights per scenario and party%s.\nScenarios: %s.\n\n"),
		NumParties, Options.Seed, Options.Seed + Options.Runs - 1, Options.Runs, Options.bNoIntents ? TEXT(", enemies ignoring intents") : TEXT(""), *ScenarioList);
	Markdown += FString::Printf(TEXT("Mean over the parties: Standard win %.1f%%, Boss win %.1f%%, Standard HP left %.1f%%. Boss win spread (best minus worst party) %.1f points.\n\n"),
		Mean(All, [](const FMixParty& P) { return P.StdWin(); }), Mean(All, [](const FMixParty& P) { return P.BossWin(); }),
		Mean(All, [](const FMixParty& P) { return P.StdHP(); }),
		[&Parties]() { double Lo = 100.0, Hi = 0.0; for (const FMixParty& P : Parties) { Lo = FMath::Min(Lo, P.BossWin()); Hi = FMath::Max(Hi, P.BossWin()); } return Hi - Lo; }());

	// Parties, best Boss win rate first.
	TArray<const FMixParty*> Sorted;
	for (const FMixParty& Party : Parties)
	{
		Sorted.Add(&Party);
	}
	Sorted.Sort([](const FMixParty& A, const FMixParty& B)
	{
		if (A.BossWin() != B.BossWin())
		{
			return A.BossWin() > B.BossWin();
		}
		return A.Mask < B.Mask;
	});
	Markdown += TEXT("## Parties\n\nBest Boss win rate first. Damage/round per hero is over every scenario.\n\n| Party | Standard win | Boss win | Standard HP left | Rounds (Std / Boss) | Heroes lost/fight | Warrior dmg | Cleric dmg | Rogue dmg | Magus dmg |\n| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |\n");
	for (const FMixParty* Party : Sorted)
	{
		Markdown += FString::Printf(TEXT("| %s | %.1f%% | %.1f%% | %.1f%% | %.1f / %.1f | %.2f | %.2f | %.2f | %.2f | %.2f |\n"),
			*Party->Label, Party->StdWin(), Party->BossWin(), Party->StdHP(), Party->StdLen(), Party->BossLen(), Party->Lost(),
			Party->HeroDamagePerRound[0], Party->HeroDamagePerRound[1], Party->HeroDamagePerRound[2], Party->HeroDamagePerRound[3]);
	}

	// Each subclass against its sibling, averaged over the 8 parties that hold it.
	Markdown += TEXT("\n## Subclasses\n\nEach subclass averaged over the 8 parties that include it.\n\n| Class | Subclass | Standard win | Boss win | Standard HP left | Its damage/round |\n| --- | --- | --- | --- | --- | --- |\n");
	for (int32 Class = 0; Class < NumClasses; ++Class)
	{
		for (int32 Pick = 0; Pick < 2; ++Pick)
		{
			auto Has = [Class, Pick](const FMixParty& P) { return ((P.Mask >> Class) & 1) == Pick; };
			Markdown += FString::Printf(TEXT("| %s | %s | %.1f%% | %.1f%% | %.1f%% | %.2f |\n"), Classes[Class].Class, Classes[Class].Units[Pick],
				Mean(Has, [](const FMixParty& P) { return P.StdWin(); }), Mean(Has, [](const FMixParty& P) { return P.BossWin(); }),
				Mean(Has, [](const FMixParty& P) { return P.StdHP(); }), Mean(Has, [Class](const FMixParty& P) { return P.HeroDamagePerRound[Class]; }));
		}
	}

	// Pairings: for two classes, the Boss win rate of each of the 4 subclass pairs, averaged over the other two slots.
	// Interaction = how much the pairs on the diagonal beat the pairs off it, halved: positive means the first subclasses
	// work better with each other (and the second with each other) than the subclasses' separate averages predict.
	Markdown += TEXT("\n## Pairings\n\nBoss win rate for each pair of subclasses, averaged over the 4 parties that hold the pair. ")
		TEXT("Synergy is the pair's rate minus what the two subclasses' own averages predict; a pairing well above zero works together, one well below gets in each other's way.\n\n")
		TEXT("| Pair | Boss win | Standard HP left | Synergy (Boss win) |\n| --- | --- | --- | --- |\n");
	const double GrandBoss = Mean(All, [](const FMixParty& P) { return P.BossWin(); });
	for (int32 A = 0; A < NumClasses; ++A)
	{
		for (int32 B = A + 1; B < NumClasses; ++B)
		{
			for (int32 PickA = 0; PickA < 2; ++PickA)
			{
				for (int32 PickB = 0; PickB < 2; ++PickB)
				{
					auto HasPair = [A, B, PickA, PickB](const FMixParty& P) { return ((P.Mask >> A) & 1) == PickA && ((P.Mask >> B) & 1) == PickB; };
					auto HasA = [A, PickA](const FMixParty& P) { return ((P.Mask >> A) & 1) == PickA; };
					auto HasB = [B, PickB](const FMixParty& P) { return ((P.Mask >> B) & 1) == PickB; };
					const double Pair = Mean(HasPair, [](const FMixParty& P) { return P.BossWin(); });
					const double Predicted = Mean(HasA, [](const FMixParty& P) { return P.BossWin(); }) + Mean(HasB, [](const FMixParty& P) { return P.BossWin(); }) - GrandBoss;
					Markdown += FString::Printf(TEXT("| %s + %s | %.1f%% | %.1f%% | %+.1f |\n"), Classes[A].Short[PickA], Classes[B].Short[PickB], Pair,
						Mean(HasPair, [](const FMixParty& P) { return P.StdHP(); }), Pair - Predicted);
				}
			}
		}
	}
	// Stacked parties against the mixed ones.
	const FMixParty* BestMixed = Sorted.Num() > 0 ? Sorted[0] : nullptr;
	Markdown += TEXT("\n## Stacked parties\n\nFour heroes of one subclass, on the same scenarios. A stacked party that beats the best mixed party means variety isn't paying off yet.\n\n| Party | Standard win | Boss win | Standard HP left | Rounds (Std / Boss) | Heroes lost/fight | Beats the best mixed party |\n| --- | --- | --- | --- | --- | --- | --- |\n");
	int32 StackedAhead = 0;
	for (const FMixParty& Party : Stacked)
	{
		const bool bAhead = BestMixed && Party.BossWin() > BestMixed->BossWin();
		StackedAhead += bAhead ? 1 : 0;
		Markdown += FString::Printf(TEXT("| %s | %.1f%% | %.1f%% | %.1f%% | %.1f / %.1f | %.2f | %s |\n"),
			*Party.Label, Party.StdWin(), Party.BossWin(), Party.StdHP(), Party.StdLen(), Party.BossLen(), Party.Lost(), bAhead ? TEXT("yes") : TEXT(""));
	}
	if (BestMixed)
	{
		Markdown += FString::Printf(TEXT("\nBest mixed party: %s at %.1f%% Boss wins. %d of %d stacked parties beat it.\n"), *BestMixed->Label, BestMixed->BossWin(), StackedAhead, Stacked.Num());
		UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: best mixed party %s, Boss %.1f%%; %d of %d stacked parties beat it"), *BestMixed->Label, BestMixed->BossWin(), StackedAhead, Stacked.Num());
	}
	// Overall (every scenario the same weight) and each scenario: the best mixed parties against every stacked one.
	TArray<const FMixParty*> ByOverall;
	for (const FMixParty& Party : Parties)
	{
		ByOverall.Add(&Party);
	}
	ByOverall.Sort([](const FMixParty& A, const FMixParty& B)
	{
		return A.Overall() > B.Overall() || (A.Overall() == B.Overall() && A.Mask < B.Mask);
	});
	Markdown += TEXT("\n## By scenario\n\nWin rate in each scenario. Overall weighs every scenario the same. Mixed rows are the mean of all 16 mixed parties and the 4 best by Overall.\n\n| Party | Overall |");
	for (const FString& Scenario : Scenarios)
	{
		Markdown += FString::Printf(TEXT(" %s |"), *Scenario);
	}
	Markdown += TEXT("\n| --- | --- |");
	for (int32 Index = 0; Index < Scenarios.Num(); ++Index)
	{
		Markdown += TEXT(" --- |");
	}
	Markdown += TEXT("\n");
	auto ScenarioRow = [&Markdown, &Scenarios](const FString& Label, double Overall, TFunctionRef<double(int32)> Win)
	{
		Markdown += FString::Printf(TEXT("| %s | %.1f%% |"), *Label, Overall);
		for (int32 Index = 0; Index < Scenarios.Num(); ++Index)
		{
			Markdown += FString::Printf(TEXT(" %.0f%% |"), Win(Index));
		}
		Markdown += TEXT("\n");
	};
	ScenarioRow(TEXT("Mixed (mean)"), Mean(All, [](const FMixParty& P) { return P.Overall(); }),
		[&](int32 Index) { return Mean(All, [Index](const FMixParty& P) { return P.ScenarioWin.IsValidIndex(Index) ? P.ScenarioWin[Index] : 0.0; }); });
	for (int32 Rank = 0; Rank < FMath::Min(4, ByOverall.Num()); ++Rank)
	{
		const FMixParty* Party = ByOverall[Rank];
		ScenarioRow(Party->Label, Party->Overall(), [Party](int32 Index) { return Party->ScenarioWin.IsValidIndex(Index) ? Party->ScenarioWin[Index] : 0.0; });
	}
	int32 StackedAheadOverall = 0;
	for (const FMixParty& Party : Stacked)
	{
		StackedAheadOverall += (ByOverall.Num() > 0 && Party.Overall() > ByOverall[0]->Overall()) ? 1 : 0;
		ScenarioRow(Party.Label, Party.Overall(), [&Party](int32 Index) { return Party.ScenarioWin.IsValidIndex(Index) ? Party.ScenarioWin[Index] : 0.0; });
	}
	if (ByOverall.Num() > 0)
	{
		Markdown += FString::Printf(TEXT("\nBest mixed party overall: %s at %.1f%%. %d of %d stacked parties beat it.\n"),
			*ByOverall[0]->Label, ByOverall[0]->Overall(), StackedAheadOverall, Stacked.Num());
		UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: best mixed party overall %s, %.1f%%; %d of %d stacked parties beat it"),
			*ByOverall[0]->Label, ByOverall[0]->Overall(), StackedAheadOverall, Stacked.Num());
	}
	// Fourth front-liner: each swap against the mixed party it came from.
	if (Swapped.Num() == NumParties * NumSwapKinds)
	{
		Markdown += TEXT("\n## Fourth front-liner\n\nEach mixed party with its Rogue or its Magus swapped for the Warrior or Cleric subclass it doesn't hold. ")
			TEXT("A swap that wins more often means the backliner isn't worth its slot. Delta is the swap's Overall minus the original's, in points.\n\n")
			TEXT("| Swap | Mean delta | Swaps that beat the original | Best swap delta | Worst swap delta |\n| --- | --- | --- | --- | --- |\n");
		const TCHAR* const SwapNames[NumSwapKinds] = { TEXT("Rogue for the other Warrior"), TEXT("Rogue for the other Cleric"), TEXT("Magus for the other Warrior"), TEXT("Magus for the other Cleric") };
		int32 TotalAhead = 0;
		double TotalDelta = 0.0;
		for (int32 Kind = 0; Kind < NumSwapKinds; ++Kind)
		{
			double Sum = 0.0, Best = -1000.0, Worst = 1000.0;
			int32 Ahead = 0;
			for (int32 Base = 0; Base < NumParties; ++Base)
			{
				const double Delta = Swapped[Base * NumSwapKinds + Kind].Overall() - Parties[Base].Overall();
				Sum += Delta;
				Best = FMath::Max(Best, Delta);
				Worst = FMath::Min(Worst, Delta);
				Ahead += Delta > 0.0 ? 1 : 0;
			}
			TotalAhead += Ahead;
			TotalDelta += Sum;
			Markdown += FString::Printf(TEXT("| %s | %+.1f | %d of %d | %+.1f | %+.1f |\n"), SwapNames[Kind], Sum / NumParties, Ahead, NumParties, Best, Worst);
		}
		Markdown += FString::Printf(TEXT("\nAll swaps: mean delta %+.1f points, %d of %d beat the original.\n"), TotalDelta / Swapped.Num(), TotalAhead, Swapped.Num());
		UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: fourth front-liner swaps: mean delta %+.1f points, %d of %d beat the original"), TotalDelta / Swapped.Num(), TotalAhead, Swapped.Num());
	}
	Markdown += TEXT("\nShort names: Grd Guardian, Brs Berserker, Mnd Mender, Zlt Zealot, Asn Assassin, Mrk Marksman, Evk Evoker, Enc Enchanter.\n");

	const bool bSaved = CombatSimSave(FString::Printf(TEXT("mix_seed%lld_x%d%s.md"), Options.Seed, Options.Runs,
		*(FString(Options.bNoIntents ? TEXT("_nointents") : TEXT("")) + (Options.bRollDecks ? TEXT("_rolled") : TEXT(""))
			+ (Options.DeckProfile.IsNone() ? FString() : TEXT("_deck") + Options.DeckProfile.ToString()))), Markdown);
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
		const int32 Roll = Rng.RangeInclusive(1, Sides);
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

// ---- p36: -Mode=Site (overworld build steps 2 and 3) ----
namespace
{
	/**
	 * Site: a fresh party plays generated sites (SimSite) for one day each: doors, traps, chests, events, sneaking and
	 * fights, with checks played through each hero's utility deck (SimChecks). Flags:
	 *   -Party=A                 one lineup (A, B, C or ids joined with '+')
	 *   -Level=1                 party level; picks each template's encounter pool
	 *   -Sites=a,b               templates from SimData/sites.json (default: all of them)
	 *   -Runs=200 -Seed=1        each run generates its own site
	 *   -NoSneak                 never try to sneak past fights
	 *   -Explore=60 -Retreat=35  explore branches at or above this party HP %, retreat below that one with no rests left
	 *   -Confident=0.8 -MinGain=0.15   utility card AI: play nothing above this pass chance; play a card worth at least this
	 *   -Preview                 only print one generated site per template
	 * Writes sites_<party>_L<level>_seed<seed>_x<runs>.md to Saved/SimRuns.
	 */
	int32 CombatSimRunSite(const FString& Params)
	{
		FString PartySpec = TEXT("A");
		FParse::Value(*Params, TEXT("Party="), PartySpec);
		int32 Level = 1;
		FParse::Value(*Params, TEXT("Level="), Level);
		FString SiteList;
		FParse::Value(*Params, TEXT("Sites="), SiteList, false);
		int32 Runs = 200;
		FParse::Value(*Params, TEXT("Runs="), Runs);
		int64 Seed = 1;
		FParse::Value(*Params, TEXT("Seed="), Seed);

		FSimContent Content;
		if (!LoadProjectSimContent(Content))
		{
			return 1;
		}
		const FString SimDataDir = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")));
		TArray<FString> Errors;
		FSimUtilityContent Utility;
		FSimSiteTemplates Templates;
		FSimUtilityContent::LoadFromDirectory(SimDataDir, Utility, Errors);
		Utility.Validate(Content, Errors);
		FSimSiteTemplates::LoadFromDirectory(SimDataDir, Templates, Errors);
		Templates.Validate(Content, Errors);
		for (const FString& Error : Errors)
		{
			UE_LOG(LogAdventuringHarness, Error, TEXT("  %s"), *Error);
		}
		if (Errors.Num() > 0)
		{
			return 1;
		}

		SimSite::FBatchOptions Options;
		Options.Party = CombatSimParseParty(PartySpec);
		Options.PartyLabel = CombatSimPartyLabel(PartySpec);
		Options.Level = Level;
		Options.Runs = Runs;
		Options.Seed = static_cast<uint64>(Seed);
		TArray<FString> Names;
		SiteList.ParseIntoArray(Names, TEXT(","), true);
		for (const FString& Name : Names)
		{
			Options.Templates.Add(FName(*Name.TrimStartAndEnd()));
		}
		if (Options.Templates.Num() == 0)
		{
			for (const TPair<FName, FSimSiteTemplate>& Pair : Templates.Templates)
			{
				Options.Templates.Add(Pair.Key);
			}
			Options.Templates.Sort([](const FName& A, const FName& B) { return A.LexicalLess(B); });
		}
		Options.Run.bSneak = !FParse::Param(*Params, TEXT("NoSneak"));
		FParse::Value(*Params, TEXT("Explore="), Options.Run.ExploreAbovePercent);
		FParse::Value(*Params, TEXT("Retreat="), Options.Run.RetreatBelowPercent);
		FParse::Value(*Params, TEXT("Confident="), Options.Run.Policy.ConfidentAt);
		FParse::Value(*Params, TEXT("MinGain="), Options.Run.Policy.MinGain);
		if (Options.Party.Num() == 0 || Runs <= 0)
		{
			UE_LOG(LogAdventuringHarness, Error, TEXT("CombatSim: Site needs a party and Runs > 0."));
			return 1;
		}

		if (FParse::Param(*Params, TEXT("Preview")))
		{
			for (const FName TemplateId : Options.Templates)
			{
				const FSimSiteTemplate* Template = Templates.Find(TemplateId);
				FSimSite Site;
				if (Template && SimSite::Generate(Content, *Template, Level, Options.Seed, Site, Errors))
				{
					UE_LOG(LogAdventuringHarness, Display, TEXT("%s\n%s"), *Template->Name, *SimSite::Preview(Site));
				}
			}
			return Errors.Num() == 0 ? 0 : 1;
		}

		FSimBasicAI PartyAI;
		FSimBasicAI EnemyAI;
		const FString Text = SimSite::RunBatch(Content, Utility, Templates, Options, PartyAI, EnemyAI, Errors);
		for (const FString& Error : Errors)
		{
			UE_LOG(LogAdventuringHarness, Error, TEXT("  %s"), *Error);
		}
		UE_LOG(LogAdventuringHarness, Display, TEXT("%s"), *Text);
		const FString FileName = FString::Printf(TEXT("sites_%s_L%d_seed%lld_x%d%s.md"), *Options.PartyLabel, Level, Seed, Runs,
			Options.Run.bSneak ? TEXT("") : TEXT("_nosneak"));
		return CombatSimSave(FileName, Text) && Errors.Num() == 0 ? 0 : 1;
	}
}

// ---- p38: -Mode=Sweep (balance sweeps) ----
namespace
{
	/**
	 * Sweep: shuffled parties of each size play fresh fights, endurance runs and generated sites (SimBalance). Flags:
	 *   -Level=1 -Seed=1
	 *   -Sizes=3,4,5,6 -Parties=40      parties drawn per size, from -Pool=a+b+... (default: every hero template)
	 *   -FightRuns=40 -EnduranceRuns=20 -EnduranceFights=30 -CampEvery=3 -SiteRuns=20
	 *   -EnemyHP=80 -EnemiesRemoved=1   campaign difficulty
	 *   -EliteHP=100 -BossHP=100 -LeaderBySize=3:70,6:140 -RegularBySize=5:95 -ExactBudget   encounter tuning by tier and party size (p40)
	 *   -RestHeal=25 -RestoreSides=4 -RestsPerDay=2   short rest rules (p40)
	 *   -ExpeditionRuns=0 -ExpeditionSites=8 -ExpeditionDays=12 -BossReady=0   expeditions and boss readiness (p40)
 *   -PlayerLike | -Parley -Prepare -PrepareHP=80 -RestExhausted=3 -Camps=1 -CampAmbush=20 -LongRestAfter=6   player-like expeditions (p42)
	 *   -Tag=name                       added to the file names
	 * Encounters come from the site templates' pools at that level. Writes sweep_L<level>_seed<seed>[_tag].md and .csv to Saved/SimRuns.
	 */
	int32 CombatSimRunSweep(const FString& Params)
	{
		FSimContent Content;
		if (!LoadProjectSimContent(Content))
		{
			return 1;
		}
		const FString SimDataDir = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")));
		TArray<FString> Errors;
		FSimUtilityContent Utility;
		FSimSiteTemplates Templates;
		FSimUtilityContent::LoadFromDirectory(SimDataDir, Utility, Errors);
		FSimSiteTemplates::LoadFromDirectory(SimDataDir, Templates, Errors);
		Templates.Validate(Content, Errors);
		if (Errors.Num() > 0)
		{
			for (const FString& Error : Errors)
			{
				UE_LOG(LogAdventuringHarness, Error, TEXT("  %s"), *Error);
			}
			return 1;
		}

		FSimSweepOptions Options;
		FParse::Value(*Params, TEXT("Level="), Options.Level);
		int64 Seed = 1;
		FParse::Value(*Params, TEXT("Seed="), Seed);
		Options.Seed = static_cast<uint64>(Seed);
		FString SizeList;
		if (FParse::Value(*Params, TEXT("Sizes="), SizeList, false))
		{
			TArray<FString> Parts;
			SizeList.ParseIntoArray(Parts, TEXT(","), true);
			Options.Sizes.Reset();
			for (const FString& Part : Parts)
			{
				int32 Size = 0;
				for (int32 Index = 0; Index < Part.Len(); ++Index)
				{
					Size = Size * 10 + (Part[Index] - TEXT('0'));
				}
				Options.Sizes.Add(Size);
			}
		}
		FParse::Value(*Params, TEXT("Parties="), Options.PartiesPerSize);
		FParse::Value(*Params, TEXT("FightRuns="), Options.FightRuns);
		FParse::Value(*Params, TEXT("EnduranceRuns="), Options.EnduranceRuns);
		FParse::Value(*Params, TEXT("EnduranceFights="), Options.EnduranceFights);
		FParse::Value(*Params, TEXT("CampEvery="), Options.CampEvery);
		FParse::Value(*Params, TEXT("SiteRuns="), Options.SiteRuns);
		FParse::Value(*Params, TEXT("EnemyHP="), Options.Rules.EnemyHPPercent);
		FParse::Value(*Params, TEXT("EnemiesRemoved="), Options.Rules.EnemiesRemoved);
		FParse::Value(*Params, TEXT("EliteHP="), Options.Rules.EliteHPPercent);
		FParse::Value(*Params, TEXT("BossHP="), Options.Rules.BossHPPercent);
		FParse::Value(*Params, TEXT("EnemyAccuracy="), Options.Rules.EnemyAccuracyBonus);
		FParse::Value(*Params, TEXT("EnemyDamage="), Options.Rules.EnemyDamageBonus);
		Options.bUseEncounterTuning = !FParse::Param(*Params, TEXT("NoEncounterTuning"));
		FParse::Value(*Params, TEXT("RestHeal="), Options.Rules.ShortRestHealPercent);
		FParse::Value(*Params, TEXT("RestoreSides="), Options.Rules.ShortRestRestoreSides);
		FParse::Value(*Params, TEXT("RestsPerDay="), Options.Rules.ShortRestsPerDay);
		Options.Rules.bExactEnemyBudget = FParse::Param(*Params, TEXT("ExactBudget"));
		FParse::Value(*Params, TEXT("ExpeditionRuns="), Options.ExpeditionRuns);
		FParse::Value(*Params, TEXT("ExpeditionSites="), Options.ExpeditionSites);
		FParse::Value(*Params, TEXT("ExpeditionDays="), Options.ExpeditionDays);
		FParse::Value(*Params, TEXT("BossReady="), Options.SiteOptions.BossReadyPercent);
		if (FParse::Param(*Params, TEXT("PlayerLike")))
		{
			Options.SiteOptions.bParley = true;
			Options.SiteOptions.bPrepare = true;
			Options.SiteOptions.RestExhaustedPerHero = 3;
			Options.SiteOptions.CampsPerSite = 1;
		}
		Options.SiteOptions.bParley = Options.SiteOptions.bParley || FParse::Param(*Params, TEXT("Parley"));
		Options.SiteOptions.bPrepare = Options.SiteOptions.bPrepare || FParse::Param(*Params, TEXT("Prepare"));
		FParse::Value(*Params, TEXT("PrepareHP="), Options.SiteOptions.PrepareHPPercent);
		FParse::Value(*Params, TEXT("RestExhausted="), Options.SiteOptions.RestExhaustedPerHero);
		FParse::Value(*Params, TEXT("Camps="), Options.SiteOptions.CampsPerSite);
		FParse::Value(*Params, TEXT("CampAmbush="), Options.SiteOptions.CampAmbushPercent);
		FParse::Value(*Params, TEXT("LongRestAfter="), Options.SiteOptions.LongRestAfterFights);
		Options.bExpeditionRecruit = FParse::Param(*Params, TEXT("Recruit"));
		FParse::Value(*Params, TEXT("InjuryLimit="), Options.Rules.InjuryLimit);
		FParse::Value(*Params, TEXT("CampInjuries="), Options.Rules.CampInjuriesHealed);
		FParse::Value(*Params, TEXT("InjuryHP="), Options.Rules.InjuryMaxHPPercent);
		const auto Digits = [](const FString& Text)
		{
			int32 Value = 0;
			for (int32 Index = 0; Index < Text.Len(); ++Index)
			{
				const TCHAR Char = Text[Index];
				if (Char < TEXT('0') || Char > TEXT('9'))
				{
					return -1;
				}
				Value = Value * 10 + (Char - TEXT('0'));
			}
			return Text.Len() > 0 ? Value : -1;
		};
		const auto ParseBySize = [&Params, &Digits](const TCHAR* Flag, TArray<int32>& OutTable, bool bSigned = false)
		{
			FString Spec;
			if (!FParse::Value(*Params, Flag, Spec, false))
			{
				return;
			}
			TArray<FString> Pairs;
			Spec.ParseIntoArray(Pairs, TEXT(","), true);
			for (const FString& Pair : Pairs)
			{
				FString SizeText, PercentText;
				if (Pair.Split(TEXT(":"), &SizeText, &PercentText))
				{
					const int32 Size = Digits(SizeText);
					const int32 Percent = bSigned && PercentText.StartsWith(TEXT("-")) ? -Digits(PercentText.Mid(1)) : Digits(PercentText);
					if (Size > 0 && Size <= 12 && (Percent > 0 || bSigned))
					{
						while (OutTable.Num() <= Size)
						{
							OutTable.Add(0);
						}
						OutTable[Size] = Percent;
					}
				}
			}
		};
		ParseBySize(TEXT("LeaderBySize="), Options.Rules.LeaderHPPercentBySize);
		ParseBySize(TEXT("RegularBySize="), Options.Rules.RegularHPPercentBySize);
		ParseBySize(TEXT("RegularAccBySize="), Options.Rules.RegularAccuracyBySize, true);
		ParseBySize(TEXT("RegularDmgBySize="), Options.Rules.RegularDamageBySize, true);
		ParseBySize(TEXT("LeaderAccBySize="), Options.Rules.LeaderAccuracyBySize, true);
		ParseBySize(TEXT("LeaderDmgBySize="), Options.Rules.LeaderDamageBySize, true);
		FString Tag;
		FParse::Value(*Params, TEXT("Tag="), Tag);
		Options.Roles = SimBalance::DefaultRoles();

		FString PoolSpec;
		if (FParse::Value(*Params, TEXT("Pool="), PoolSpec, false))
		{
			Options.Pool = CombatSimParseParty(PoolSpec);
		}
		else
		{
			for (const TPair<FName, FSimUnitTemplate>& Pair : Content.Units)
			{
				if (Pair.Value.IsHero())
				{
					Options.Pool.Add(Pair.Key);
				}
			}
			Options.Pool.Sort([](const FName& A, const FName& B) { return A.LexicalLess(B); });
		}

		// Encounters: the union of the site templates' pools at this level (highest pool at or below it).
		TArray<FName> TemplateIds;
		for (const TPair<FName, FSimSiteTemplate>& Pair : Templates.Templates)
		{
			TemplateIds.Add(Pair.Key);
		}
		TemplateIds.Sort([](const FName& A, const FName& B) { return A.LexicalLess(B); });
		Options.SiteTemplates = TemplateIds;
		for (const FName Id : TemplateIds)
		{
			const FSimSiteTemplate& Template = Templates.Templates[Id];
			const FSimSiteLevelPool* Best = nullptr;
			int32 BestLevel = 0;
			for (const TPair<int32, FSimSiteLevelPool>& Pool : Template.Pools)
			{
				if (Pool.Key <= Options.Level && Pool.Key > BestLevel)
				{
					Best = &Pool.Value;
					BestLevel = Pool.Key;
				}
			}
			if (!Best)
			{
				continue;
			}
			for (const FName Scenario : Best->Fights) { Options.Standard.AddUnique(Scenario); }
			for (const FName Scenario : Best->Elites) { Options.Elite.AddUnique(Scenario); }
			Options.Boss.AddUnique(Best->Boss);
		}

		// -Only=<scenario>: fresh fights against that one encounter (calibration). -Tune=<scenario>:<hp>[:<accuracy>[:<damage>]]
		// overrides its sites.json tuning; several separated by commas.
		FString Only;
		if (FParse::Value(*Params, TEXT("Only="), Only))
		{
			const FName OnlyId(*Only);
			for (TArray<FName>* List : { &Options.Standard, &Options.Elite, &Options.Boss })
			{
				const bool bHas = List->Contains(OnlyId);
				List->Reset();
				if (bHas)
				{
					List->Add(OnlyId);
				}
			}
		}
		FString TuneSpec;
		if (FParse::Value(*Params, TEXT("Tune="), TuneSpec, false))
		{
			TArray<FString> Entries;
			TuneSpec.ParseIntoArray(Entries, TEXT(","), true);
			for (const FString& Entry : Entries)
			{
				TArray<FString> Parts;
				Entry.ParseIntoArray(Parts, TEXT(":"), false);
				if (Parts.Num() < 2 || Digits(Parts[1]) <= 0)
				{
					UE_LOG(LogAdventuringHarness, Error, TEXT("CombatSim: bad -Tune entry '%s'"), *Entry);
					return 1;
				}
				const auto Signed = [&Digits](const FString& Text)
				{
					return Text.StartsWith(TEXT("-")) ? -Digits(Text.Mid(1)) : Digits(Text);
				};
				FSimEncounterTuning Tuning;
				Tuning.HPPercent = Digits(Parts[1]);
				Tuning.Accuracy = Parts.Num() > 2 ? Signed(Parts[2]) : 0;
				Tuning.Damage = Parts.Num() > 3 ? Signed(Parts[3]) : 0;
				Templates.Encounters.Add(FName(*Parts[0]), Tuning);
			}
		}
		const TArray<TArray<FName>> Parties = SimBalance::DrawParties(Options);
		UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: sweep of %d parties at level %d"), Parties.Num(), Options.Level);
		FSimBasicAI PartyAI;
		FSimBasicAI EnemyAI;
		TArray<FSimSweepParty> Results;
		for (int32 Index = 0; Index < Parties.Num(); ++Index)
		{
			Results.Add(SimBalance::Measure(Content, Utility, Templates, Options, Parties[Index], Options.Seed * 10000 + static_cast<uint64>(Index),
				PartyAI, EnemyAI, Errors));
			if (Errors.Num() > 0)
			{
				break;
			}
		}
		for (const FString& Error : Errors)
		{
			UE_LOG(LogAdventuringHarness, Error, TEXT("  %s"), *Error);
		}
		const FString Base = FString::Printf(TEXT("sweep_L%d_seed%lld%s"), Options.Level, Seed, Tag.IsEmpty() ? TEXT("") : *(TEXT("_") + Tag));
		const bool bSaved = CombatSimSave(Base + TEXT(".md"), SimBalance::Summary(Options, Results))
			&& CombatSimSave(Base + TEXT(".csv"), SimBalance::ToCsv(Options, Results));
		return bSaved && Errors.Num() == 0 ? 0 : 1;
	}
}

// ---- p44: -Mode=World (world map step 1), p45: areas (step 2) ----
namespace
{
	const TCHAR* CombatSimTravelKind(ESimTravelEventKind Kind)
	{
		switch (Kind)
		{
		case ESimTravelEventKind::Depart: return TEXT("depart");
		case ESimTravelEventKind::Hostile: return TEXT("hostile");
		case ESimTravelEventKind::Friendly: return TEXT("friendly");
		case ESimTravelEventKind::Camp: return TEXT("camp");
		case ESimTravelEventKind::CampAmbush: return TEXT("camp ambush");
		case ESimTravelEventKind::Arrive: return TEXT("arrive");
		default: return TEXT("?");
		}
	}

	/** World: generates the campaign's world map and its zones' areas, walks a party around it and draws both maps (see p44, p45). */
	int32 CombatSimRunWorld(const FString& Params)
	{
		int64 Seed = 1;
		FParse::Value(*Params, TEXT("Seed="), Seed);
		int32 Walk = 6;
		FParse::Value(*Params, TEXT("Walk="), Walk);
		FString PartySpec = TEXT("A");
		FParse::Value(*Params, TEXT("Party="), PartySpec);

		FSimContent Content;
		if (!LoadProjectSimContent(Content))
		{
			return 1;
		}
		const FString SimDataDir = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")));
		TArray<FString> Errors;
		FSimUtilityContent Utility;
		FSimSiteTemplates Sites;
		FSimWorldRules Rules;
		FSimAreaRules AreaRules;
		FSimWorld World;
		FSimUtilityContent::LoadFromDirectory(SimDataDir, Utility, Errors);
		FSimSiteTemplates::LoadFromDirectory(SimDataDir, Sites, Errors);
		FSimWorldRules::LoadFromDirectory(SimDataDir, Rules, Errors);
		FSimAreaRules::LoadFromDirectory(SimDataDir, AreaRules, Errors);
		if (Errors.Num() == 0 && AreaRules.Validate(Rules, Content, Utility, Sites, Errors))
		{
			SimWorld::Generate(Rules, static_cast<uint64>(Seed), World, Errors);
		}
		TArray<FSimArea> Areas;
		for (int32 Zone = 0; Errors.Num() == 0 && Zone < World.Zones.Num(); ++Zone)
		{
			SimArea::Generate(AreaRules, Rules, World, Zone, Areas.AddDefaulted_GetRef(), Errors);
		}
		FSimPartyState Party;
		TArray<FSimHeroSheet> Sheets;
		FSimAreaExploreOptions Explore;
		if (Errors.Num() == 0 && SimCampaign::CreateParty(Content, CombatSimParseParty(PartySpec), 1, static_cast<uint64>(Seed), 0, Explore.Rules, Party, Errors))
		{
			SimChecks::GiveUtilityDecks(Content, Utility, Party, Explore.Rules);
			SimChecks::BuildSheets(Content, Utility, Party, 1, Sheets, Errors);
		}
		for (const FString& Error : Errors)
		{
			UE_LOG(LogAdventuringHarness, Error, TEXT("  %s"), *Error);
		}
		if (Errors.Num() > 0)
		{
			return 1;
		}

		FSimWorldKnowledge Map = SimWorld::StartKnowledge(World);
		FSimWorldClock Clock;
		FSimRng Rng(static_cast<uint64>(Seed), 302);
		FSimRng AreaRng(static_cast<uint64>(Seed), 404);
		FString Log = FString::Printf(TEXT("\n## The party's walk (%d trips from %s, party %s)\n\n"), Walk, *World.Zones[World.Start].Name,
			*CombatSimPartyLabel(PartySpec));
		TArray<int32> LastPath;
		TArray<bool> Explored;
		Explored.Init(false, World.Zones.Num());
		int32 Here = World.Start;
		const auto ExploreHere = [&](int32 Zone)
		{
			if (Explored[Zone])
			{
				return;
			}
			Explored[Zone] = true;
			// A night in a settlement or at a camp between areas: the party walks each new area fresh.
			SimCampaign::Camp(Party, Explore.Rules);
			const FSimAreaVisit Visit = SimArea::Explore(AreaRules, World, Map, Areas[Zone], Utility, Sheets, Party, Explore, AreaRng);
			Log += FString::Printf(TEXT("\n#### Exploring %s (%d NPCs met, events %d passed / %d failed, %d fights, %d rumors, %d hidden ways found)\n\n"),
				*World.Zones[Zone].Name, Visit.Npcs, Visit.EventsPassed, Visit.EventsFailed, Visit.Fights, Visit.Rumors, Visit.SecretsFound);
			Log += SimArea::DescribeVisit(Areas[Zone], World, Visit);
		};
		ExploreHere(Here);
		for (int32 Trip = 0; Trip < Walk; ++Trip)
		{
			TArray<int32> Targets;
			for (const FSimWorldZone& Zone : World.Zones)
			{
				if (Map.IsKnown(Zone.Index) && !Map.IsVisited(Zone.Index))
				{
					Targets.Add(Zone.Index);
				}
			}
			if (Targets.Num() == 0)
			{
				break;
			}
			const int32 To = Targets[Rng.RangeInclusive(0, Targets.Num() - 1)];
			FSimTravelPlan Plan = SimWorld::PlanTravel(World, Map, Here, To);
			LastPath = Plan.Path;
			const FSimTravelResult Result = SimWorld::ContinueTravel(Rules, World, Map, Clock, Plan, Rng, false);
			Log += FString::Printf(TEXT("\n### Trip %d: %s to %s (%.1f hours, %d camps, %d hostile, %d friendly)\n\n"), Trip + 1,
				*World.Zones[Here].Name, *World.Zones[To].Name, Result.Hours, Result.Camps, Result.Hostile, Result.Friendly);
			for (const FSimTravelEvent& Event : Result.Events)
			{
				FString What;
				if (Event.Kind == ESimTravelEventKind::Hostile || Event.Kind == ESimTravelEventKind::CampAmbush)
				{
					What = Event.Scenario.ToString();
				}
				else if (Event.Kind == ESimTravelEventKind::Friendly)
				{
					What = Event.Text + (Event.RevealedZone != INDEX_NONE ? FString::Printf(TEXT(", who tell of %s"), *World.Zones[Event.RevealedZone].Name) : FString());
				}
				else if (Event.Kind == ESimTravelEventKind::Arrive)
				{
					What = World.Zones[Event.From].Name;
				}
				const FString Where = Event.Route != INDEX_NONE && Event.Kind != ESimTravelEventKind::Arrive
					? FString::Printf(TEXT(" (%.0f%% along the %s from %s)"), Event.Along * 100.0, SimWorldEnums::ToString(World.Routes[Event.Route].Kind), *World.Zones[Event.From].Name)
					: FString();
				Log += FString::Printf(TEXT("- Day %d, %02d:%02d %s: %s%s\n"), Event.Day, FMath::FloorToInt(Event.Hour),
					FMath::FloorToInt((Event.Hour - FMath::FloorToInt(Event.Hour)) * 60.0), CombatSimTravelKind(Event.Kind), *What, *Where);
			}
			Here = To;
			ExploreHere(Here);
		}

		FString AreaText = TEXT("\n## Areas\n\n");
		for (const FSimArea& Area : Areas)
		{
			AreaText += SimArea::Describe(Area, World) + TEXT("\n");
		}
		const FString Base = FString::Printf(TEXT("world_seed%lld"), Seed);
		const FString Text = FString::Printf(TEXT("# World map, seed %lld\n\n"), Seed) + SimWorld::Describe(World, &Map) + Log + AreaText;
		const bool bSaved = CombatSimSave(Base + TEXT(".md"), Text)
			&& CombatSimSave(Base + TEXT("_full.svg"), SimWorld::ToSvg(World))
			&& CombatSimSave(Base + TEXT("_party.svg"), SimWorld::ToSvg(World, &Map, LastPath));
		return bSaved ? 0 : 1;
	}
}
