#!/usr/bin/env python3
"""p42: -Mode=Sweep flags for player-like expeditions (overworld thread, 2026-11-29). Idempotent. Needs p40.
  -Parley                talk down ordinary fights (Social, medium DC); talking to an elite sends one guard off
  -Prepare -PrepareHP=80 scout and prepare before an elite or boss: on a pass, the drop and enemies at 80% HP
  -RestExhausted=0       also short rest when the party averages this many exhausted cards per hero
  -Camps=0 -CampAmbush=20   camps inside a site instead of turning back (a day each), and the wandering-fight chance
  -LongRestAfter=0       adventuring-day cadence: camp after this many fights since the last long rest (6 normal, 12 stress)
  -PlayerLike            shorthand: -Parley -Prepare -RestExhausted=3 -Camps=1"""
import sys, os
p = os.path.join(sys.argv[1], 'Source/AdventuringHarness/Private/CombatSimCommandlet.cpp')
s = open(p, newline='').read(); crlf = '\r\n' in s; s = s.replace('\r\n', '\n')
if 'PlayerLike' in s:
    print('p42: already applied'); sys.exit(0)
old = '''\t\tFParse::Value(*Params, TEXT("BossReady="), Options.SiteOptions.BossReadyPercent);
'''
if old not in s:
    sys.exit('p42: BossReady anchor not found (apply p40 first)')
new = old + '''\t\tif (FParse::Param(*Params, TEXT("PlayerLike")))
\t\t{
\t\t\tOptions.SiteOptions.bParley = true;
\t\t\tOptions.SiteOptions.bPrepare = true;
\t\t\tOptions.SiteOptions.RestExhaustedPerHero = 3;
\t\t\tOptions.SiteOptions.CampsPerSite = 1;
\t\t}
\t\tOptions.SiteOptions.bParley = Options.SiteOptions.bParley || FParse::Param(*Params, TEXT("Parley"));
\t\tOptions.SiteOptions.bPrepare = Options.SiteOptions.bPrepare || FParse::Param(*Params, TEXT("Prepare"));
\t\tFParse::Value(*Params, TEXT("PrepareHP="), Options.SiteOptions.PrepareHPPercent);
\t\tFParse::Value(*Params, TEXT("RestExhausted="), Options.SiteOptions.RestExhaustedPerHero);
\t\tFParse::Value(*Params, TEXT("Camps="), Options.SiteOptions.CampsPerSite);
\t\tFParse::Value(*Params, TEXT("CampAmbush="), Options.SiteOptions.CampAmbushPercent);
\t\tFParse::Value(*Params, TEXT("LongRestAfter="), Options.SiteOptions.LongRestAfterFights);
'''
s = s.replace(old, new, 1)
doc_old = ''' *   -ExpeditionRuns=0 -ExpeditionSites=8 -ExpeditionDays=12 -BossReady=0   expeditions and boss readiness (p40)
'''
if doc_old in s:
    s = s.replace(doc_old, doc_old + ''' *   -PlayerLike | -Parley -Prepare -PrepareHP=80 -RestExhausted=3 -Camps=1 -CampAmbush=20 -LongRestAfter=6   player-like expeditions (p42)
''', 1)
if crlf:
    s = s.replace('\n', '\r\n')
open(p, 'w', newline='').write(s)
print('p42: applied')
