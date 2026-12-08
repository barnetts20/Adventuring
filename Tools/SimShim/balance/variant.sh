#!/bin/bash
# Expedition check of the current sites.json tuning (overworld thread, 2026-11-29).
#
#   variant.sh <sim binary> <name> [parties per size] [expeditions per party] [extra sweep flags...]
#
# Runs levels 1 and 5, party sizes 3 to 6, and prints one summary line per level (fresh win rates, site wipes,
# 8-site expedition survival). Writes Saved/SimRuns/sweep_L<level>_seed3_v_<name>_s<size>.csv and
# Saved/SimRuns/variant_<name>.md (sweep_report.py).
BIN=$1; NAME=$2; P=${3:-20}; E=${4:-6}; shift 4
HERE=$(cd "$(dirname "$0")" && pwd)
cd "${SIM_PROJECT:-$PWD}"
POOL=${POOL:-guardian_warrior+berserker_warrior+warlord_warrior+assassin_rogue+marksman_rogue+trickster_rogue+evoker_magus+enchanter_magus+esper_magus+wild_sorcerer+godtouched_sorcerer+mender_cleric+zealot_cleric+oracle_cleric}
for L in 1 5; do for S in 3 4 5 6; do
  echo "$BIN -Project=. -Mode=Sweep -Level=$L -Seed=3 -Sizes=$S -Parties=$P -FightRuns=20 -EnduranceRuns=0 -SiteRuns=4 -ExpeditionRuns=$E -BossReady=50 -Pool=$POOL -Tag=v_${NAME}_s$S $* > /dev/null 2>&1"
done; done | xargs -P ${JOBS:-4} -I{} bash -c "{}"
cd Saved/SimRuns
python3 "$HERE/sweep_report.py" "Variant $NAME: $*" "variant_$NAME.md" sweep_L1_seed3_v_${NAME}_s*.csv sweep_L5_seed3_v_${NAME}_s*.csv > /dev/null
python3 - "$NAME" <<'PY'
import csv, glob, sys
name = sys.argv[1]
for L in (1, 5):
    rows = []
    for f in sorted(glob.glob('sweep_L%d_seed3_v_%s_s*.csv' % (L, name))): rows += list(csv.DictReader(open(f)))
    m = lambda k, r=rows: sum(float(x[k]) for x in r) / len(r)
    out = '%s L%d' % (name, L)
    for S in (3, 4, 5, 6):
        r = [x for x in rows if int(x['Size']) == S]
        out += ' | s%d ord %.0f boss %.0f wipe %.0f exp %.0f' % (S, m('StandardWin', r), m('BossWin', r), m('SiteWipe', r), m('ExpeditionSurvive', r))
    out += ' || all: ordinary %.1f, elite %.1f, boss %.1f, site clear %.1f, site wipe %.1f, expedition %.1f, sites %.1f, deaths %.2f' % (
        m('StandardWin'), m('EliteWin'), m('BossWin'), m('SiteClear'), m('SiteWipe'), m('ExpeditionSurvive'), m('ExpeditionSites'), m('ExpeditionLost'))
    print(out)
PY
