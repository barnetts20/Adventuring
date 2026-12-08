#!/usr/bin/env python3
"""p40: -Mode=Sweep tuning flags for the p39 knobs and the rest rules (overworld thread, 2026-11-29). Idempotent.
  -EliteHP=100 -BossHP=100        Elite and Boss max HP percent, on top of -EnemyHP
  -LeaderBySize=3:70,5:120,6:140  Elite and Boss HP percent by party size
  -RegularBySize=3:110,5:95       regular enemies' HP percent by party size
  -RegularAccBySize= -RegularDmgBySize= -LeaderAccBySize= -LeaderDmgBySize=   to-hit and damage deltas by size, e.g. 3:-1,6:2
  -EnemyAccuracy=0 -EnemyDamage=0 every enemy's to-hit and flat damage, on top of sites.json encounter tuning
  -NoEncounterTuning              ignore the per-encounter tuning in sites.json
  -Only=<scenario>                fresh fights against that one encounter only (calibration)
  -Tune=<scenario>:<hp>[:<acc>[:<dmg>]],...   override an encounter's sites.json tuning
  -ExactBudget                    regular enemies' HP lands the party-size budget exactly
  -RestHeal=25 -RestoreSides=4    short rest heal percent, exhausted cards back per short rest (1dN)
  -RestsPerDay=2                  short rests per day
  -ExpeditionRuns=0 -ExpeditionSites=8 -ExpeditionDays=12   chains of sites with camps between (SimSite::RunExpedition)
  -BossReady=0                    rest, then turn back, before a boss when party HP is below this percent
  -Recruit                        expeditions replace dead heroes with fresh recruits at camp
  -InjuryLimit=3 -CampInjuries=1 -InjuryHP=10   injury rules"""
import sys, os
p = os.path.join(sys.argv[1], 'Source/AdventuringHarness/Private/CombatSimCommandlet.cpp')
s = open(p, newline='').read(); crlf = '\r\n' in s; s = s.replace('\r\n', '\n')
if 'LeaderBySize=' in s:
    print('p40: already applied'); sys.exit(0)
old = '''\t\tFParse::Value(*Params, TEXT("EnemiesRemoved="), Options.Rules.EnemiesRemoved);
\t\tFString Tag;
\t\tFParse::Value(*Params, TEXT("Tag="), Tag);
\t\tOptions.Roles = SimBalance::DefaultRoles();
'''
if old not in s:
    sys.exit('p40: sweep anchor not found')
new = '''\t\tFParse::Value(*Params, TEXT("EnemiesRemoved="), Options.Rules.EnemiesRemoved);
\t\tFParse::Value(*Params, TEXT("EliteHP="), Options.Rules.EliteHPPercent);
\t\tFParse::Value(*Params, TEXT("BossHP="), Options.Rules.BossHPPercent);
\t\tFParse::Value(*Params, TEXT("EnemyAccuracy="), Options.Rules.EnemyAccuracyBonus);
\t\tFParse::Value(*Params, TEXT("EnemyDamage="), Options.Rules.EnemyDamageBonus);
\t\tOptions.bUseEncounterTuning = !FParse::Param(*Params, TEXT("NoEncounterTuning"));
\t\tFParse::Value(*Params, TEXT("RestHeal="), Options.Rules.ShortRestHealPercent);
\t\tFParse::Value(*Params, TEXT("RestoreSides="), Options.Rules.ShortRestRestoreSides);
\t\tFParse::Value(*Params, TEXT("RestsPerDay="), Options.Rules.ShortRestsPerDay);
\t\tOptions.Rules.bExactEnemyBudget = FParse::Param(*Params, TEXT("ExactBudget"));
\t\tFParse::Value(*Params, TEXT("ExpeditionRuns="), Options.ExpeditionRuns);
\t\tFParse::Value(*Params, TEXT("ExpeditionSites="), Options.ExpeditionSites);
\t\tFParse::Value(*Params, TEXT("ExpeditionDays="), Options.ExpeditionDays);
\t\tFParse::Value(*Params, TEXT("BossReady="), Options.SiteOptions.BossReadyPercent);
\t\tOptions.bExpeditionRecruit = FParse::Param(*Params, TEXT("Recruit"));
\t\tFParse::Value(*Params, TEXT("InjuryLimit="), Options.Rules.InjuryLimit);
\t\tFParse::Value(*Params, TEXT("CampInjuries="), Options.Rules.CampInjuriesHealed);
\t\tFParse::Value(*Params, TEXT("InjuryHP="), Options.Rules.InjuryMaxHPPercent);
\t\tconst auto Digits = [](const FString& Text)
\t\t{
\t\t\tint32 Value = 0;
\t\t\tfor (int32 Index = 0; Index < Text.Len(); ++Index)
\t\t\t{
\t\t\t\tconst TCHAR Char = Text[Index];
\t\t\t\tif (Char < TEXT('0') || Char > TEXT('9'))
\t\t\t\t{
\t\t\t\t\treturn -1;
\t\t\t\t}
\t\t\t\tValue = Value * 10 + (Char - TEXT('0'));
\t\t\t}
\t\t\treturn Text.Len() > 0 ? Value : -1;
\t\t};
\t\tconst auto ParseBySize = [&Params, &Digits](const TCHAR* Flag, TArray<int32>& OutTable, bool bSigned = false)
\t\t{
\t\t\tFString Spec;
\t\t\tif (!FParse::Value(*Params, Flag, Spec, false))
\t\t\t{
\t\t\t\treturn;
\t\t\t}
\t\t\tTArray<FString> Pairs;
\t\t\tSpec.ParseIntoArray(Pairs, TEXT(","), true);
\t\t\tfor (const FString& Pair : Pairs)
\t\t\t{
\t\t\t\tFString SizeText, PercentText;
\t\t\t\tif (Pair.Split(TEXT(":"), &SizeText, &PercentText))
\t\t\t\t{
\t\t\t\t\tconst int32 Size = Digits(SizeText);
\t\t\t\t\tconst int32 Percent = bSigned && PercentText.StartsWith(TEXT("-")) ? -Digits(PercentText.Mid(1)) : Digits(PercentText);
\t\t\t\t\tif (Size > 0 && Size <= 12 && (Percent > 0 || bSigned))
\t\t\t\t\t{
\t\t\t\t\t\twhile (OutTable.Num() <= Size)
\t\t\t\t\t\t{
\t\t\t\t\t\t\tOutTable.Add(0);
\t\t\t\t\t\t}
\t\t\t\t\t\tOutTable[Size] = Percent;
\t\t\t\t\t}
\t\t\t\t}
\t\t\t}
\t\t};
\t\tParseBySize(TEXT("LeaderBySize="), Options.Rules.LeaderHPPercentBySize);
\t\tParseBySize(TEXT("RegularBySize="), Options.Rules.RegularHPPercentBySize);
\t\tParseBySize(TEXT("RegularAccBySize="), Options.Rules.RegularAccuracyBySize, true);
\t\tParseBySize(TEXT("RegularDmgBySize="), Options.Rules.RegularDamageBySize, true);
\t\tParseBySize(TEXT("LeaderAccBySize="), Options.Rules.LeaderAccuracyBySize, true);
\t\tParseBySize(TEXT("LeaderDmgBySize="), Options.Rules.LeaderDamageBySize, true);
\t\tFString Tag;
\t\tFParse::Value(*Params, TEXT("Tag="), Tag);
\t\tOptions.Roles = SimBalance::DefaultRoles();
'''
s = s.replace(old, new, 1)
s = s.replace(''' *   -EnemyHP=80 -EnemiesRemoved=1   campaign difficulty
''', ''' *   -EnemyHP=80 -EnemiesRemoved=1   campaign difficulty
\t *   -EliteHP=100 -BossHP=100 -LeaderBySize=3:70,6:140 -RegularBySize=5:95 -ExactBudget   encounter tuning by tier and party size (p40)
\t *   -RestHeal=25 -RestoreSides=4 -RestsPerDay=2   short rest rules (p40)
\t *   -ExpeditionRuns=0 -ExpeditionSites=8 -ExpeditionDays=12 -BossReady=0   expeditions and boss readiness (p40)
''', 1)
old2 = '''\t\tconst TArray<TArray<FName>> Parties = SimBalance::DrawParties(Options);
\t\tUE_LOG(LogAdventuringHarness, Display, TEXT("CombatSim: sweep of %d parties at level %d"), Parties.Num(), Options.Level);
'''
if old2 not in s:
    sys.exit('p40: sweep parties anchor not found')
new2 = '''\t\t// -Only=<scenario>: fresh fights against that one encounter (calibration). -Tune=<scenario>:<hp>[:<accuracy>[:<damage>]]
\t\t// overrides its sites.json tuning; several separated by commas.
\t\tFString Only;
\t\tif (FParse::Value(*Params, TEXT("Only="), Only))
\t\t{
\t\t\tconst FName OnlyId(*Only);
\t\t\tfor (TArray<FName>* List : { &Options.Standard, &Options.Elite, &Options.Boss })
\t\t\t{
\t\t\t\tconst bool bHas = List->Contains(OnlyId);
\t\t\t\tList->Reset();
\t\t\t\tif (bHas)
\t\t\t\t{
\t\t\t\t\tList->Add(OnlyId);
\t\t\t\t}
\t\t\t}
\t\t}
\t\tFString TuneSpec;
\t\tif (FParse::Value(*Params, TEXT("Tune="), TuneSpec, false))
\t\t{
\t\t\tTArray<FString> Entries;
\t\t\tTuneSpec.ParseIntoArray(Entries, TEXT(","), true);
\t\t\tfor (const FString& Entry : Entries)
\t\t\t{
\t\t\t\tTArray<FString> Parts;
\t\t\t\tEntry.ParseIntoArray(Parts, TEXT(":"), false);
\t\t\t\tif (Parts.Num() < 2 || Digits(Parts[1]) <= 0)
\t\t\t\t{
\t\t\t\t\tUE_LOG(LogAdventuringHarness, Error, TEXT("CombatSim: bad -Tune entry '%s'"), *Entry);
\t\t\t\t\treturn 1;
\t\t\t\t}
\t\t\t\tconst auto Signed = [&Digits](const FString& Text)
\t\t\t\t{
\t\t\t\t\treturn Text.StartsWith(TEXT("-")) ? -Digits(Text.Mid(1)) : Digits(Text);
\t\t\t\t};
\t\t\t\tFSimEncounterTuning Tuning;
\t\t\t\tTuning.HPPercent = Digits(Parts[1]);
\t\t\t\tTuning.Accuracy = Parts.Num() > 2 ? Signed(Parts[2]) : 0;
\t\t\t\tTuning.Damage = Parts.Num() > 3 ? Signed(Parts[3]) : 0;
\t\t\t\tTemplates.Encounters.Add(FName(*Parts[0]), Tuning);
\t\t\t}
\t\t}
''' + old2
s = s.replace(old2, new2, 1)
if crlf: s = s.replace('\n', '\r\n')
open(p, 'w', newline='').write(s); print('p40: applied')
