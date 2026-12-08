import sys, os
root = sys.argv[1]
def edit(path, pairs):
    p = os.path.join(root, path)
    s = open(p, newline='').read()
    for old, new in pairs:
        n = s.count(old)
        assert n == 1, (path, n, old[:60])
        s = s.replace(old, new)
    open(p, 'w', newline='').write(s)
H = 'Source/AdventuringHarness/Private/CombatSimCommandlet.h'
C = 'Source/AdventuringHarness/Private/CombatSimCommandlet.cpp'
edit(H, [
(""" *   Dice               Roll one die many times""",
""" *   Mix                Every one-of-each party: 2 subclasses per class, so 16 parties, each run over the Report's
 *                      scenarios. Writes mix_*.md: a row per party (Standard and Boss win rates, HP left, rounds,
 *                      heroes lost), each subclass against its sibling, and a 2x2 table per pair of classes that shows
 *                      which subclass pairings do better together than apart.
 *                      -Scenarios=...  -Runs=100  -Seed=1  -NoIntents
 *   Dice               Roll one die many times"""),
("""	int32 RunReport(const FString& Params);
""", """	int32 RunReport(const FString& Params);
	int32 RunMix(const FString& Params);
"""),
])
edit(C, [
("""	if (Mode.Equals(TEXT("Dice"), ESearchCase::IgnoreCase))
	{
		return RunDice(Params);
	}

	UE_LOG(LogAdventuringHarness, Error, TEXT("CombatSim: unknown -Mode=%s (expected Inspect, Run, Report or Dice)"), *Mode);""",
"""	if (Mode.Equals(TEXT("Mix"), ESearchCase::IgnoreCase))
	{
		return RunMix(Params);
	}
	if (Mode.Equals(TEXT("Dice"), ESearchCase::IgnoreCase))
	{
		return RunDice(Params);
	}

	UE_LOG(LogAdventuringHarness, Error, TEXT("CombatSim: unknown -Mode=%s (expected Inspect, Run, Report, Mix or Dice)"), *Mode);"""),
("""int32 UCombatSimCommandlet::RunDice(const FString& Params)
{""",
"""int32 UCombatSimCommandlet::RunMix(const FString& Params)
{
	FCombatSimBatchOptions Options;
	Options.Runs = 100;
	ParseCombatSimBatchOptions(Params, Options);
	FString ScenarioList = TEXT("bandit_ambush_l1,bandit_ambush_l5,bandit_ambush_l11,bandit_captain_l1,bandit_captain_l5,bandit_captain_l11,ogre_den_l1");
	FParse::Value(*Params, TEXT("Scenarios="), ScenarioList, false);
	TArray<FString> Scenarios;
	ScenarioList.ParseIntoArray(Scenarios, TEXT(","), true);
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

	// Party order is the slot order on the scenario's party tiles: Warrior and Cleric in front, Rogue and Magus behind.
	struct FMixClass
	{
		const TCHAR* Class;
		const TCHAR* Units[2];
		const TCHAR* Short[2];
	};
	const FMixClass Classes[] = {
		{ TEXT("Warrior"), { TEXT("guardian_warrior"), TEXT("berserker_warrior") }, { TEXT("Grd"), TEXT("Brs") } },
		{ TEXT("Cleric"), { TEXT("mender_cleric"), TEXT("zealot_cleric") }, { TEXT("Mnd"), TEXT("Zlt") } },
		{ TEXT("Rogue"), { TEXT("assassin_rogue"), TEXT("marksman_rogue") }, { TEXT("Asn"), TEXT("Mrk") } },
		{ TEXT("Magus"), { TEXT("evoker_magus"), TEXT("enchanter_magus") }, { TEXT("Evk"), TEXT("Enc") } },
	};
	constexpr int32 NumClasses = UE_ARRAY_COUNT(Classes);
	constexpr int32 NumParties = 1 << NumClasses;

	struct FMixParty
	{
		int32 Mask = 0; // bit c set: the second subclass of class c
		FString Label;
		int64 StdRuns = 0, StdWins = 0, StdRounds = 0, StdHPStart = 0, StdHPEnd = 0, StdAlive = 0;
		int64 BossRuns = 0, BossWins = 0, BossRounds = 0, BossAlive = 0;
		TArray<double> HeroDamagePerRound; // per class slot, over every scenario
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

	for (int32 Mask = 0; Mask < NumParties; ++Mask)
	{
		FMixParty& Party = Parties.AddDefaulted_GetRef();
		Party.Mask = Mask;
		Options.Party.Reset();
		TArray<FString> Names;
		for (int32 Class = 0; Class < NumClasses; ++Class)
		{
			const int32 Pick = (Mask >> Class) & 1;
			Options.Party.Add(FName(Classes[Class].Units[Pick]));
			Names.Add(Classes[Class].Short[Pick]);
		}
		Party.Label = FString::Join(Names, TEXT("+"));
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
		UE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: %-16s Standard %5.1f%% (HP left %4.1f%%)  Boss %5.1f%%  heroes lost/fight %.2f"),
			*Party.Label, Party.StdWin(), Party.StdHP(), Party.BossWin(), Party.Lost());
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

	FString Markdown = FString::Printf(TEXT("# Combat sim mix report\\n\\nAll %d one-of-each parties (Warrior, Cleric, Rogue, Magus), seeds %lld..%lld, %d fights per scenario and party%s.\\nScenarios: %s.\\n\\n"),
		NumParties, Options.Seed, Options.Seed + Options.Runs - 1, Options.Runs, Options.bNoIntents ? TEXT(", enemies ignoring intents") : TEXT(""), *ScenarioList);
	Markdown += FString::Printf(TEXT("Mean over the parties: Standard win %.1f%%, Boss win %.1f%%, Standard HP left %.1f%%. Boss win spread (best minus worst party) %.1f points.\\n\\n"),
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
	Markdown += TEXT("## Parties\\n\\nBest Boss win rate first. Damage/round per hero is over every scenario.\\n\\n| Party | Standard win | Boss win | Standard HP left | Rounds (Std / Boss) | Heroes lost/fight | Warrior dmg | Cleric dmg | Rogue dmg | Magus dmg |\\n| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |\\n");
	for (const FMixParty* Party : Sorted)
	{
		Markdown += FString::Printf(TEXT("| %s | %.1f%% | %.1f%% | %.1f%% | %.1f / %.1f | %.2f | %.2f | %.2f | %.2f | %.2f |\\n"),
			*Party->Label, Party->StdWin(), Party->BossWin(), Party->StdHP(), Party->StdLen(), Party->BossLen(), Party->Lost(),
			Party->HeroDamagePerRound[0], Party->HeroDamagePerRound[1], Party->HeroDamagePerRound[2], Party->HeroDamagePerRound[3]);
	}

	// Each subclass against its sibling, averaged over the 8 parties that hold it.
	Markdown += TEXT("\\n## Subclasses\\n\\nEach subclass averaged over the 8 parties that include it.\\n\\n| Class | Subclass | Standard win | Boss win | Standard HP left | Its damage/round |\\n| --- | --- | --- | --- | --- | --- |\\n");
	for (int32 Class = 0; Class < NumClasses; ++Class)
	{
		for (int32 Pick = 0; Pick < 2; ++Pick)
		{
			auto Has = [Class, Pick](const FMixParty& P) { return ((P.Mask >> Class) & 1) == Pick; };
			Markdown += FString::Printf(TEXT("| %s | %s | %.1f%% | %.1f%% | %.1f%% | %.2f |\\n"), Classes[Class].Class, Classes[Class].Units[Pick],
				Mean(Has, [](const FMixParty& P) { return P.StdWin(); }), Mean(Has, [](const FMixParty& P) { return P.BossWin(); }),
				Mean(Has, [](const FMixParty& P) { return P.StdHP(); }), Mean(Has, [Class](const FMixParty& P) { return P.HeroDamagePerRound[Class]; }));
		}
	}

	// Pairings: for two classes, the Boss win rate of each of the 4 subclass pairs, averaged over the other two slots.
	// Interaction = how much the pairs on the diagonal beat the pairs off it, halved: positive means the first subclasses
	// work better with each other (and the second with each other) than the subclasses' separate averages predict.
	Markdown += TEXT("\\n## Pairings\\n\\nBoss win rate for each pair of subclasses, averaged over the 4 parties that hold the pair. ")
		TEXT("Synergy is the pair's rate minus what the two subclasses' own averages predict; a pairing well above zero works together, one well below gets in each other's way.\\n\\n")
		TEXT("| Pair | Boss win | Standard HP left | Synergy (Boss win) |\\n| --- | --- | --- | --- |\\n");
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
					Markdown += FString::Printf(TEXT("| %s + %s | %.1f%% | %.1f%% | %+.1f |\\n"), Classes[A].Short[PickA], Classes[B].Short[PickB], Pair,
						Mean(HasPair, [](const FMixParty& P) { return P.StdHP(); }), Pair - Predicted);
				}
			}
		}
	}
	Markdown += TEXT("\\nShort names: Grd Guardian, Brs Berserker, Mnd Mender, Zlt Zealot, Asn Assassin, Mrk Marksman, Evk Evoker, Enc Enchanter.\\n");

	const bool bSaved = CombatSimSave(FString::Printf(TEXT("mix_seed%lld_x%d%s.md"), Options.Seed, Options.Runs,
		Options.bNoIntents ? TEXT("_nointents") : TEXT("")), Markdown);
	return bSaved ? 0 : 1;
}

int32 UCombatSimCommandlet::RunDice(const FString& Params)
{"""),
])
print("ok")
