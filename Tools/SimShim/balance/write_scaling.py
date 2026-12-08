#!/usr/bin/env python3
"""Write size calibrations (<dir>/L<level>_s<size>_<tier>.json) into SimData/sites.json "partyScaling" "levels"."""
import json, glob, os, sys, re
src = sys.argv[1]
p = os.path.join(os.environ.get('SIM_PROJECT', os.getcwd()), 'SimData/sites.json')
d = json.load(open(p))
ps = d.get('partyScaling', {})
ps['exactEnemyBudget'] = True
levels = ps.get('levels', {})
for f in sorted(glob.glob(os.path.join(src, 'L*_s*_*.json'))):
    r = json.load(open(f))
    L = levels.setdefault(str(r['level']), {})
    who = 'regular' if r['tier'] == 'o' else 'leader'
    for key, val, default in (('%sHP' % who, r['percent'], 100), ('%sAccuracy' % who, r.get('accuracy', 0), 0), ('%sDamage' % who, r.get('damage', 0), 0)):
        t = L.setdefault(key, {})
        t[str(r['size'])] = val
for L in levels.values():
    for k in list(L):
        if all(v == 0 for v in L[k].values()) and not k.endswith('HP'):
            del L[k]
        else:
            L[k] = dict(sorted(L[k].items()))
ps['levels'] = dict(sorted(levels.items(), key=lambda kv: int(kv[0])))
d['partyScaling'] = ps
json.dump(d, open(p, 'w'), indent=1); open(p, 'a').write('\n')
print(json.dumps(ps, indent=1))
