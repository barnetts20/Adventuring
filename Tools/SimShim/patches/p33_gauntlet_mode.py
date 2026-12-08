# Adds -Mode=Gauntlet to the CombatSim commandlet. Usage: python3 p33_gauntlet_mode.py <project dir>
import sys, pathlib
proj = pathlib.Path(sys.argv[1])
p = proj / "Source/AdventuringHarness/Private/CombatSimCommandlet.cpp"
s = p.read_text()
if "CombatSimRunGauntlet" in s:
    print("already patched"); sys.exit(0)

def once(old, new):
    global s
    assert s.count(old) == 1, old[:80]
    s = s.replace(old, new)

once('#include "SimContent.h"\n', '#include "SimCampaign.h"\n#include "SimContent.h"\n')

once('int32 UCombatSimCommandlet::Main(const FString& Params)\n{',
'''namespace
{
	int32 CombatSimRunGauntlet(const FString& Params);
}

int32 UCombatSimCommandlet::Main(const FString& Params)
{''')

once('''	if (Mode.Equals(TEXT("Dice"), ESearchCase::IgnoreCase))
	{
		return RunDice(Params);
	}
''', '''	if (Mode.Equals(TEXT("Dice"), ESearchCase::IgnoreCase))
	{
		return RunDice(Params);
	}
	if (Mode.Equals(TEXT("Gauntlet"), ESearchCase::IgnoreCase))
	{
		return CombatSimRunGauntlet(Params);
	}
''')
once('(expected Inspect, Run, Report, Mix or Dice)', '(expected Inspect, Run, Report, Mix, Dice or Gauntlet)')

GAUNTLET = r'''namespace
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
	 *   -Supplies=10
	 * Writes gauntlet_<party>_seed<seed>_x<runs>.md to Saved/SimRuns.
	 */
	int32 CombatSimRunGauntlet(const FString& Params)
	{
		FString PartySpec = TEXT("A");
		FParse::Value(*Params, TEXT("Party="), PartySpec);
		FString ScenarioList = TEXT("bandit_ambush_l1,bandit_ambush_l1,ogre_den_l1,bandit_ambush_l1,bandit_captain_l1");
		FParse::Value(*Params, TEXT("Scenarios="), ScenarioList);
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

		const int32 Count = Options.Scenarios.Num();
		TArray<int32> Reached, Won, Downs, Deaths, HeroesIn, RestShort, RestCamp;
		TArray<double> HPStartPct, HPEndPct;
		for (TArray<int32>* A : { &Reached, &Won, &Downs, &Deaths, &HeroesIn, &RestShort, &RestCamp }) { A->Init(0, Count); }
		HPStartPct.Init(0.0, Count);
		HPEndPct.Init(0.0, Count);
		int32 Cleared = 0;
		int64 HeroesLost = 0;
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
				Downs[Index] += Fight.Downed;
				Deaths[Index] += Fight.Died;
				HeroesIn[Index] += Fight.HeroesIn;
				RestShort[Index] += Fight.RestAfter == 1 ? 1 : 0;
				RestCamp[Index] += Fight.RestAfter == 2 ? 1 : 0;
				const double Max = FMath::Max(1, Fight.PartyMaxHP);
				HPStartPct[Index] += 100.0 * Fight.PartyHPStart / Max;
				HPEndPct[Index] += 100.0 * Fight.PartyHPEnd / Max;
			}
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
		Text += FString::Printf(TEXT("Rests: %s%s. Mana %s. Supplies %d.\n\n"),
			Options.bShortRestBetween ? TEXT("a short rest after each fight (2 a day)") : TEXT("none between fights"),
			Options.CampEvery > 0 ? *FString::Printf(TEXT(", camp every %d fights"), Options.CampEvery) : TEXT(""),
			bCarryMana ? TEXT("carries between fights") : TEXT("starts full every fight"), Options.Supplies);
		Text += FString::Printf(TEXT("Cleared all %d fights: **%.1f%%**. Heroes lost per run: %.2f. Injuries left on survivors per run: %.2f.\n\n"),
			Count, 100.0 * Cleared / Runs, static_cast<double>(HeroesLost) / Runs, static_cast<double>(InjuriesLeft) / Runs);
		Text += TEXT("| # | Scenario | Reached % | Won % of reached | Heroes in | HP in % | HP out % | Downs | Deaths | Rest after |\n");
		Text += TEXT("| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |\n");
		for (int32 Index = 0; Index < Count; ++Index)
		{
			const int32 N = FMath::Max(1, Reached[Index]);
			Text += FString::Printf(TEXT("| %d | %s | %.1f | %.1f | %.2f | %.1f | %.1f | %.2f | %.2f | %s |\n"), Index + 1,
				*Options.Scenarios[Index].ToString(), 100.0 * Reached[Index] / Runs, 100.0 * Won[Index] / N,
				static_cast<double>(HeroesIn[Index]) / N, HPStartPct[Index] / N, HPEndPct[Index] / N,
				static_cast<double>(Downs[Index]) / N, static_cast<double>(Deaths[Index]) / N,
				RestCamp[Index] > 0 ? TEXT("camp") : (RestShort[Index] > 0 ? TEXT("short") : TEXT("-")));
		}
		UE_LOG(LogAdventuringHarness, Display, TEXT("%s"), *Text);

		const FString FileName = FString::Printf(TEXT("gauntlet_%s_seed%lld_x%d%s%s%s.md"), *PartyLabel, Seed, Runs,
			Options.bShortRestBetween ? TEXT("") : TEXT("_norest"),
			Options.CampEvery > 0 ? *FString::Printf(TEXT("_camp%d"), Options.CampEvery) : TEXT(""),
			bCarryMana ? TEXT("_carrymana") : TEXT(""));
		return CombatSimSave(FileName, Text) ? 0 : 1;
	}
}

'''
once('int32 UCombatSimCommandlet::RunFights(const FString& Params)\n{', GAUNTLET + 'int32 UCombatSimCommandlet::RunFights(const FString& Params)\n{')
p.write_text(s)
print("patched", p)
