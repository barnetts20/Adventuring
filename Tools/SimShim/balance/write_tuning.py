#!/usr/bin/env python3
"""Write /tmp/c2/*.json encounter calibrations into SimData/sites.json "encounters"."""
import json, glob, os, sys
src = sys.argv[1] if len(sys.argv) > 1 else '/tmp/c2'
p = os.path.join(os.environ.get('SIM_PROJECT', os.getcwd()), 'SimData/sites.json')
d = json.load(open(p))
enc = d.get('encounters', {})
for f in sorted(glob.glob(os.path.join(src, '*.json'))):
    r = json.load(open(f))
    e = {'hp': r['hp']}
    if r.get('accuracy'): e['accuracy'] = r['accuracy']
    if r.get('damage'): e['damage'] = r['damage']
    e['_fresh4'] = round(r['win'], 1)
    enc[r['scenario']] = e
d['encounters'] = dict(sorted(enc.items()))
json.dump(d, open(p, 'w'), indent=1); open(p, 'a').write('\n')
print(json.dumps(d['encounters'], indent=0))
