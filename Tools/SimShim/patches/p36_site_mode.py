#!/usr/bin/env python3
"""p36: -Mode=Site in the CombatSim commandlet (overworld build steps 2 and 3).
Adds an include, a forward declaration, one dispatch branch, and a function block at the end of the file.
Touches nothing else, so it applies on top of other threads' edits. Idempotent.
Usage: p36_site_mode.py <project dir>"""
import sys, os
root = sys.argv[1]
p = os.path.join(root, 'Source/AdventuringHarness/Private/CombatSimCommandlet.cpp')
s = open(p, newline='').read()
crlf = '\r\n' in s
s = s.replace('\r\n', '\n')
if 'CombatSimRunSite' in s:
    print('p36: already applied'); sys.exit(0)

def must(old, new, count=1):
    global s
    if old not in s:
        sys.exit('p36: anchor not found: %r' % old[:80])
    s = s.replace(old, new, count)

must('#include "SimRng.h"\n', '#include "SimRng.h"\n#include "SimSite.h"\n')
must('\tint32 CombatSimRunGauntlet(const FString& Params);\n', '\tint32 CombatSimRunGauntlet(const FString& Params);\n\tint32 CombatSimRunSite(const FString& Params);\n')
must('\t\treturn CombatSimRunGauntlet(Params);\n\t}\n', '\t\treturn CombatSimRunGauntlet(Params);\n\t}\n\tif (Mode.Equals(TEXT("Site"), ESearchCase::IgnoreCase))\n\t{\n\t\treturn CombatSimRunSite(Params);\n\t}\n')
s = s.replace('Mix, Dice or Gauntlet)', 'Mix, Dice, Gauntlet or Site)')

BLOCK = r'''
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
'''
s = s.rstrip('\n') + '\n' + BLOCK
if crlf:
    s = s.replace('\n', '\r\n')
open(p, 'w', newline='').write(s)
print('p36: applied')
