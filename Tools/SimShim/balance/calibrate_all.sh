#!/bin/bash
# Numeric calibration of the campaign encounters (overworld thread, 2026-11-29).
#
#   calibrate_all.sh <sim binary> <name> <ordinary %> <elite %> <boss %> [parties] [fights]
#
# Run from the project folder (or set SIM_PROJECT). <sim binary> is the SimShim build (Tools/SimShim/shim/build.sh).
# Three passes, each writing into SimData/sites.json:
#   1. every encounter in the site pools at levels 1 and 5, for 4 heroes: "encounters" (HP, then to-hit, then damage)
#   2. regular enemies by party size 3, 5 and 6: "partyScaling" "levels" regularHP
#   3. elites and bosses by party size, with pass 2 in place: leaderHP, leaderAccuracy, leaderDamage
# Fresh fights only; check the result with an expedition sweep (variant.sh). POOL= overrides the hero pool.
set -e
BIN=$1; NAME=$2; O=$3; E=$4; B=$5; P=${6:-40}; F=${7:-50}
HERE=$(cd "$(dirname "$0")" && pwd)
export SIM_PROJECT=${SIM_PROJECT:-$PWD}
cd "$SIM_PROJECT"
POOL=${POOL:-guardian_warrior+berserker_warrior+warlord_warrior+assassin_rogue+marksman_rogue+trickster_rogue+evoker_magus+enchanter_magus+esper_magus+wild_sorcerer+godtouched_sorcerer+mender_cleric+zealot_cleric+oracle_cleric}
D="$SIM_PROJECT/Saved/SimRuns/calibration/$NAME"; mkdir -p "$D/enc" "$D/size"
JOBS=${JOBS:-4}

# Start clean: no encounter tuning, exact enemy budget on.
python3 - <<'PY'
import json, os
p = os.path.join(os.environ['SIM_PROJECT'], 'SimData/sites.json')
d = json.load(open(p)); d['encounters'] = {}; d['partyScaling'] = {'exactEnemyBudget': True}
json.dump(d, open(p, 'w'), indent=1); open(p, 'a').write('\n')
PY

# Pass 1: encounters.
python3 - "$O" "$E" "$B" > "$D/enc_jobs.txt" <<'PY'
import json, os, sys
o, e, b = sys.argv[1:4]
d = json.load(open(os.path.join(os.environ['SIM_PROJECT'], 'SimData/sites.json')))
seen = {}
for s in d['sites']:
    for L, pool in s['levels'].items():
        if L not in ('1', '5'): continue
        for f in pool['fights']: seen[f] = (L, 'o', o)
        for f in pool['elites']: seen[f] = (L, 'e', e)
        seen[pool['boss']] = (L, 'b', b)
for k, (L, t, g) in sorted(seen.items()): print(k, L, t, g)
PY
while read S L T G; do
  echo "CAL_ACC=${ENC_ACC:-0} python3 $HERE/calib2.py scenario $S $BIN $L $T $G 4 $P $F $D/enc/$S.json -Pool=$POOL"
done < "$D/enc_jobs.txt" | xargs -P $JOBS -I{} bash -c "{}"
python3 "$HERE/write_tuning.py" "$D/enc" > /dev/null

# Pass 2: regular enemies by size.
for L in 1 5; do for S in 3 5 6; do
  echo "python3 $HERE/calib2.py size $BIN $L $S o $O $P $F $D/size/L${L}_s${S}_o.json -Pool=$POOL"
done; done | xargs -P $JOBS -I{} bash -c "{}"
python3 "$HERE/write_scaling.py" "$D/size" > /dev/null

# Pass 3: elites and bosses by size, regular tables in place.
for L in 1 5; do for S in 3 5 6; do
  echo "python3 $HERE/calib2.py size $BIN $L $S b $B $P $F $D/size/L${L}_s${S}_b.json -Pool=$POOL"
done; done | xargs -P $JOBS -I{} bash -c "{}"
python3 "$HERE/write_scaling.py" "$D/size" > /dev/null
echo "calibration $NAME written to SimData/sites.json"
