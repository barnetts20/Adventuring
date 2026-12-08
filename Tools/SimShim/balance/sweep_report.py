#!/usr/bin/env python3
"""Combine sweep CSVs (SimBalance) into one markdown report. Usage: sweep_report.py title out.md a.csv b.csv ..."""
import csv, sys, statistics as st
from collections import defaultdict
title, out, files = sys.argv[1], sys.argv[2], sys.argv[3:]
rows = []
for f in files:
    rows += list(csv.DictReader(open(f)))
M = [("StandardWin","Ordinary win %"),("EliteWin","Elite win %"),("BossWin","Boss win %"),("EnduranceMedian","Endurance median"),("EnduranceClear","Endurance 30 %"),("SiteClear","Site clear %"),("SiteWipe","Site wipe %"),("SiteDeaths","Deaths per site")]
EXP = [("ExpeditionSurvive","Expedition survive %"),("ExpeditionSites","Expedition sites cleared"),("ExpeditionLost","Heroes lost per expedition")]
if rows and "ExpeditionSurvive" in rows[0] and any(float(r["ExpeditionSites"]) > 0 or float(r["ExpeditionSurvive"]) > 0 for r in rows):
    M = M + EXP
for r in rows:
    for k,_ in M: r[k] = float(r[k])
    r["Size"] = int(r["Size"]); r["Level"] = int(r["Level"])
    for k in ("Tanks","Healers","Hybrids","Supports","Warriors","Clerics","Rogues","Magi","Sorcerers"): r[k] = int(r[k])
    r["Heroes"] = r["Party"].split("+")
# Drop metrics nobody measured in these runs (all zero), e.g. endurance when -EnduranceRuns=0.
M = [(k, n) for k, n in M if any(r[k] != 0 for r in rows)]
def mean(group, k): return sum(r[k] for r in group)/len(group) if group else float('nan')
def table(label, groups):
    s = "| %s | Parties | %s |\n| --- | --- | %s |\n" % (label, " | ".join(n for _,n in M), " | ".join("---" for _ in M))
    for name, g in groups:
        s += "| %s | %d | %s |\n" % (name, len(g), " | ".join(("%.1f" % mean(g,k)) if g else "-" for k,_ in M))
    return s
o = ["# %s\n" % title]
levels = sorted(set(r["Level"] for r in rows))
for L in levels:
    R = [r for r in rows if r["Level"] == L]
    sizes = sorted(set(r["Size"] for r in R))
    o.append("## Level %d (%d parties)\n" % (L, len(R)))
    o.append("### By party size\n")
    o.append(table("Size", [("%d heroes" % n, [r for r in R if r["Size"] == n]) for n in sizes] + [("All", R)]))
    o.append("### Role coverage, all sizes\n\nTank: Guardian or Warlord. Healer: Mender or Oracle. Zealot and Godtouched count as hybrids, not healers.\n")
    cov = [("No tank, no healer", lambda r: r["Tanks"]==0 and r["Healers"]==0), ("Tank only", lambda r: r["Tanks"]>=1 and r["Healers"]==0),
           ("Healer only", lambda r: r["Tanks"]==0 and r["Healers"]>=1), ("One tank and one healer", lambda r: r["Tanks"]==1 and r["Healers"]==1),
           ("Two tanks", lambda r: r["Tanks"]>=2), ("Two healers", lambda r: r["Healers"]>=2), ("Any healer or hybrid", lambda r: r["Healers"]+r["Hybrids"]>=1),
           ("No Cleric at all", lambda r: r["Clerics"]==0)]
    o.append(table("Coverage", [(n, [r for r in R if f(r)]) for n,f in cov]))
    # subclass effect within size
    heroes = sorted(set(h for r in R for h in r["Heroes"]))
    eff = []
    for h in heroes:
        d = defaultdict(list)
        for n in sizes:
            g = [r for r in R if r["Size"] == n]
            w = [r for r in g if h in r["Heroes"]]; wo = [r for r in g if h not in r["Heroes"]]
            if w and wo:
                for k,_ in M: d[k].append(mean(w,k) - mean(wo,k))
        eff.append((h, {k: (sum(v)/len(v) if v else 0) for k,v in d.items()}))
    eff.sort(key=lambda e: -e[1].get("SiteClear",0))
    o.append("### Hero effect\n\nFor each hero: (mean with the hero) minus (mean without), within each party size, then averaged over sizes. Sorted by site clear.\n")
    o.append("| Hero | %s |\n| --- | %s |\n" % (" | ".join(n for _,n in M), " | ".join("---" for _ in M)) + "".join("| %s | %s |\n" % (h, " | ".join("%+.1f" % e.get(k,0) for k,_ in M)) for h,e in eff))
    # class duplicates
    o.append("### Class counts\n")
    o.append(table("Class count", [("%d %s" % (c, cls.lower()), [r for r in R if r[cls] == c]) for cls in ("Warriors","Clerics","Rogues","Magi") for c in (0,1,2) if any(r[cls]==c for r in R)]))
    # spread
    sc = sorted(r["SiteClear"] for r in R)
    o.append("Site clear across parties: 10th percentile %.0f%%, median %.0f%%, 90th percentile %.0f%%.\n" % (sc[len(sc)//10], sc[len(sc)//2], sc[(9*len(sc))//10]))
    R2 = sorted(R, key=lambda r: (-r["SiteClear"], -r["BossWin"]))
    def lines(g): return "| Party | Ordinary | Boss | Endurance median | Site clear | Site wipe |\n| --- | --- | --- | --- | --- | --- |\n" + "".join("| %s | %.0f | %.0f | %.1f | %.0f | %.0f |\n" % (r["Party"], r["StandardWin"], r["BossWin"], r["EnduranceMedian"], r["SiteClear"], r["SiteWipe"]) for r in g)
    o.append("### Ten best parties\n\n" + lines(R2[:10]))
    o.append("### Ten worst parties\n\n" + lines(R2[-10:]))
open(out,"w").write("\n".join(o))
print("wrote", out)
