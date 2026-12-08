#!/usr/bin/env python3
"""p38: -Mode=Sweep in the CombatSim commandlet (balance sweeps over shuffled 3-6 hero parties, SimBalance).
Adds an include, a forward declaration, one dispatch branch and a function block at the end. Idempotent. Needs p36.
Usage: p38_sweep_mode.py <project dir>"""
import sys, os
p = os.path.join(sys.argv[1], 'Source/AdventuringHarness/Private/CombatSimCommandlet.cpp')
s = open(p, newline='').read(); crlf = '\r\n' in s; s = s.replace('\r\n', '\n')
if 'CombatSimRunSweep' in s:
    print('p38: already applied'); sys.exit(0)
def must(old, new):
    global s
    if old not in s: sys.exit('p38: anchor not found: %r' % old[:80])
    s = s.replace(old, new, 1)
must('#include "SimSite.h"\n', '#include "SimSite.h"\n#include "SimBalance.h"\n')
must('\tint32 CombatSimRunSite(const FString& Params);\n', '\tint32 CombatSimRunSite(const FString& Params);\n\tint32 CombatSimRunSweep(const FString& Params);\n')
must('\t\treturn CombatSimRunSite(Params);\n\t}\n', '\t\treturn CombatSimRunSite(Params);\n\t}\n\tif (Mode.Equals(TEXT("Sweep"), ESearchCase::IgnoreCase))\n\t{\n\t\treturn CombatSimRunSweep(Params);\n\t}\n')
s = s.replace('Mix, Dice, Gauntlet or Site)', 'Mix, Dice, Gauntlet, Site or Sweep)')
BLOCK = r'''
// ---- p38: -Mode=Sweep (balance sweeps) ----
namespace
{
	/**
	 * Sweep: shuffled parties of each size play fresh fights, endurance runs and generated sites (SimBalance). Flags:
	 *   -Level=1 -Seed=1
	 *   -Sizes=3,4,5,6 -Parties=40      parties drawn per size, from -Pool=a+b+... (default: every hero template)
	 *   -FightRuns=40 -EnduranceRuns=20 -EnduranceFights=30 -CampEvery=3 -SiteRuns=20
	 *   -EnemyHP=80 -EnemiesRemoved=1   campaign difficulty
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
'''
s = s.rstrip('\n') + '\n' + BLOCK
if crlf: s = s.replace('\n', '\r\n')
open(p, 'w', newline='').write(s); print('p38: applied')
