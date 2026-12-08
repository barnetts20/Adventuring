#!/usr/bin/env python3
"""p41: more ordinary encounters for the site pools (overworld thread, 2026-11-29). Adds goblin_raid, orc_warband,
skeleton_patrol and sharpshooter_nest at levels 1 and 5, and the barrow_l1 elite, to SimData/scenarios.json, reusing existing maps and enemy
units. Appends only; idempotent."""
import sys, os, json
p = os.path.join(sys.argv[1], 'SimData/scenarios.json')
raw = open(p, newline='').read(); crlf = '\r\n' in raw
data = json.loads(raw)
have = {s['id'] for s in data['scenarios']}
maps = {s['id']: s['map'] for s in data['scenarios']}
party = [('guardian_warrior', [7, 15]), ('berserker_warrior', [9, 15]), ('assassin_rogue', [6, 16]), ('marksman_rogue', [10, 16])]
designs = {
    'goblin_raid': ('Goblin raid', 'ogre_den_l1', [
        ('goblin_skirmisher', [2, 1]), ('goblin_skirmisher', [4, 2]), ('goblin_skirmisher', [8, 1]), ('goblin_skirmisher', [10, 2]),
        ('goblin_skirmisher', [15, 1]), ('orc_brute', [9, 5]), ('bandit_archer', [14, 6]), ('goblin_skirmisher', [1, 6])]),
    'orc_warband': ('Orc warband', 'ogre_den_l1', [
        ('orc_brute', [3, 2]), ('orc_brute', [9, 1]), ('bandit_archer', [14, 1]), ('goblin_skirmisher', [7, 5]),
        ('orc_brute', [15, 5]), ('goblin_skirmisher', [1, 5]), ('bandit_archer', [10, 6])]),
    'skeleton_patrol': ('Skeleton patrol (undead resist weapons, take extra Holy)', 'crypt_l5', [
        ('skeleton_warrior', [4, 3]), ('skeleton_warrior', [12, 3]), ('skeleton_archer', [6, 0]), ('ghoul', [9, 6]),
        ('skeleton_archer', [12, 0]), ('ghoul', [3, 6]), ('skeleton_warrior', [9, 1])]),
    'barrow': ('Barrow (elite: a grave knight and its dead; undead resist weapons, take extra Holy)', 'crypt_l5', [
        ('grave_knight', [9, 1]), ('skeleton_warrior', [4, 3]), ('skeleton_warrior', [12, 3]), ('skeleton_archer', [6, 0]),
        ('skeleton_archer', [12, 0]), ('ghoul', [3, 6]), ('ghoul', [13, 6]), ('ghoul', [9, 6])], 'Elite', (1,)),
    'sharpshooter_nest': ('Sharpshooter nest (elite: two sharpshooters on high ground)', 'watchtower_l5', [
        ('bandit_sharpshooter', [6, 2]), ('bandit_sharpshooter', [12, 3]), ('bandit_cutthroat', [4, 6]), ('bandit_cutthroat', [12, 6]),
        ('goblin_skirmisher', [1, 4]), ('goblin_skirmisher', [16, 4]), ('bandit_cutthroat', [9, 6])], 'Elite', (1, 5)),
}
def unit_line(unit, team, at, level):
    lvl = ', "level": %d' % level if level > 1 else ''
    return '\t\t\t\t{ "unit": "%s", "team": "%s", "at": [%d, %d]%s }' % (unit, team, at[0], at[1], lvl)
blocks = []
added = []
for base, design in designs.items():
    name, map_from, enemies = design[:3]
    kind = design[3] if len(design) > 3 else 'Standard'
    for level in (design[4] if len(design) > 4 else (1, 5)):
        sid = '%s_l%d' % (base, level)
        if sid in have:
            continue
        lines = ['\t\t{', '\t\t\t"id": "%s",' % sid, '\t\t\t"name": "%s (level %d)",' % (name, level),
                 '\t\t\t"encounter": "%s",' % kind, '\t\t\t"map": [']
        lines += ['\t\t\t\t"%s"%s' % (row, ',' if i < len(maps[map_from]) - 1 else '') for i, row in enumerate(maps[map_from])]
        lines += ['\t\t\t],', '\t\t\t"placements": [']
        units = [unit_line(u, 'Party', a, level) for u, a in party] + [unit_line(u, 'Enemy', a, level) for u, a in enemies]
        lines += [u + (',' if i < len(units) - 1 else '') for i, u in enumerate(units)]
        lines += ['\t\t\t]', '\t\t}']
        blocks.append('\n'.join(lines))
        added.append(sid)
if not added:
    print('p41: already applied'); sys.exit(0)
text = raw.replace('\r\n', '\n').rstrip()
tail = '\t\t}\n\t]\n}'
if not text.endswith(tail):
    sys.exit('p41: scenarios.json does not end the way p41 expects')
text = text[:-len('\n\t]\n}')] + ',\n' + ',\n'.join(blocks) + '\n\t]\n}\n'
json.loads(text)
if crlf: text = text.replace('\n', '\r\n')
open(p, 'w', newline='').write(text)
print('p41: added ' + ', '.join(added))
