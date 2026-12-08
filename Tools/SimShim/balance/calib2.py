#!/usr/bin/env python3
"""Per-encounter calibration (balance sweep, 2026-11-29).
calib2.py scenario <bin> <level> <tier:o|e|b> <target> <size> <parties> <fights> <out.json> [extra sweep flags]
  Finds the encounter's tuning (hp percent, then accuracy if hp alone can't reach) so fresh parties of <size> win <target>%.
calib2.py size <bin> <level> <size> <tier> <target> <parties> <fights> <out.json> [extra]
  Finds the RegularBySize (tier o) or LeaderBySize (tier b/e) percent for <size> over every encounter of that tier."""
import sys, subprocess, csv, math, json, os
PROJ = os.environ.get('SIM_PROJECT', os.getcwd())
COL = {'o': 'StandardWin', 'e': 'EliteWin', 'b': 'BossWin'}
def sweep(binp, level, size, parties, fights, flags, tag):
    args = [binp, '-Project=.', '-Mode=Sweep', '-Level=%d' % level, '-Seed=7', '-Sizes=%d' % size, '-Parties=%d' % parties,
            '-FightRuns=%d' % fights, '-EnduranceRuns=0', '-SiteRuns=0', '-Tag=' + tag] + flags
    r = subprocess.run(args, cwd=PROJ, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if r.returncode != 0:
        sys.exit('sweep failed: ' + ' '.join(args) + '\n' + r.stdout[-2000:])
    rows = list(csv.DictReader(open(os.path.join(PROJ, 'Saved/SimRuns/sweep_L%d_seed7_%s.csv' % (level, tag)))))
    return {k: sum(float(x[v]) for x in rows) / len(rows) for k, v in COL.items()}
def logit(p):
    p = min(max(p / 100.0, 0.004), 0.996); return math.log(p / (1 - p))
def solve(f, target, lo, hi, start=100, tol=None, iters=7):
    """f(x) -> win percent, falling in x. Returns (x, win, history) with x clamped to [lo, hi]."""
    if tol is None:
        tol = min(1.0, max(0.4, (100.0 - target) * 0.25))
    hist = []
    x = start
    for _ in range(iters):
        w = f(x); hist.append((x, w))
        if abs(w - target) <= tol:
            return x, w, hist, 'ok'
        pts = sorted(set(hist))
        if len(pts) >= 2:
            Q = sorted(hist, key=lambda p: abs(p[1] - target))[:3]
            xs = [math.log(p[0]) for p in Q]; ys = [logit(p[1]) for p in Q]
            mx = sum(xs) / len(xs); my = sum(ys) / len(ys); sxx = sum((a - mx) ** 2 for a in xs)
            slope = sum((a - mx) * (b - my) for a, b in zip(xs, ys)) / sxx if sxx > 1e-9 else -3.0
            slope = min(slope, -0.8)
            bx, by = min(Q, key=lambda p: abs(p[1] - target))
            nx = math.exp(math.log(bx) + (logit(target) - logit(by)) / slope)
        else:
            nx = math.exp(math.log(x) + (logit(target) - logit(w)) / -3.0)
        nx = int(round(max(lo, min(hi, nx))))
        if any(nx == p[0] for p in hist):
            # pinned at a bound or repeating
            if nx in (lo, hi):
                return nx, dict(hist)[nx] if nx in dict(hist) else f(nx), hist, 'bound'
            nx += 1 if w > target else -1
        x = nx
    best = min(hist, key=lambda p: abs(p[1] - target))
    return best[0], best[1], hist, 'iters'
mode = sys.argv[1]
if mode == 'scenario':
    scen, binp, level, tier, target, size, parties, fights, out = sys.argv[2], sys.argv[3], int(sys.argv[4]), sys.argv[5], float(sys.argv[6]), int(sys.argv[7]), int(sys.argv[8]), int(sys.argv[9]), sys.argv[10]
    extra = sys.argv[11:]
    tag = 'c2_%s_s%d' % (scen, size)
    acc = int(os.environ.get('CAL_ACC', '0')); dmg = int(os.environ.get('CAL_DMG', '0')); log = []
    for step in range(9):
        f = lambda hp: sweep(binp, level, size, parties, fights, ['-Only=' + scen, '-Tune=%s:%d:%d:%d' % (scen, hp, acc, dmg)] + extra, tag)[tier]
        hp, w, hist, why = solve(f, target, 50, 250)
        log.append({'accuracy': acc, 'damage': dmg, 'hp': hp, 'win': w, 'history': hist, 'why': why})
        if why != 'bound':
            break
        # HP alone can't reach: to-hit first (up to 3 either way), then flat damage (up to 4 either way).
        up = hp != 50
        if (up and acc < 3) or (not up and acc > -3):
            acc += 1 if up else -1
        elif abs(dmg) < 4:
            dmg += 1 if up else -1
        else:
            break
    res = {'scenario': scen, 'level': level, 'tier': tier, 'target': target, 'size': size, 'hp': hp, 'accuracy': acc, 'damage': dmg, 'win': w, 'log': log}
    json.dump(res, open(out, 'w'), indent=1); print(json.dumps({k: res[k] for k in ('scenario', 'hp', 'accuracy', 'damage', 'win')}))
elif mode == 'size':
    binp, level, size, tier, target, parties, fights, out = sys.argv[2], int(sys.argv[3]), int(sys.argv[4]), sys.argv[5], float(sys.argv[6]), int(sys.argv[7]), int(sys.argv[8]), sys.argv[9]
    extra = sys.argv[10:]
    who = 'Regular' if tier == 'o' else 'Leader'
    hpflag = 'RegularBySize' if tier == 'o' else 'LeaderBySize'
    tag = 'c2_size_L%d_s%d_%s' % (level, size, tier)
    acc = int(os.environ.get('CAL_ACC', '0')); dmg = int(os.environ.get('CAL_DMG', '0')); start = int(os.environ.get('CAL_START', '100')); log = []
    for step in range(9):
        f = lambda pct: sweep(binp, level, size, parties, fights, ['-%s=%d:%d' % (hpflag, size, pct), '-%sAccBySize=%d:%d' % (who, size, acc),
                                                                     '-%sDmgBySize=%d:%d' % (who, size, dmg)] + extra, tag)[tier]
        pct, w, hist, why = solve(f, target, 50, 200, start=start)
        start = 100
        log.append({'accuracy': acc, 'damage': dmg, 'percent': pct, 'win': w, 'history': hist, 'why': why})
        if why != 'bound':
            break
        up = pct != 50
        if (up and acc < 3) or (not up and acc > -3):
            acc += 1 if up else -1
        elif abs(dmg) < 4:
            dmg += 1 if up else -1
        else:
            break
    res = {'level': level, 'size': size, 'tier': tier, 'percent': pct, 'accuracy': acc, 'damage': dmg, 'win': w, 'why': why, 'log': log}
    json.dump(res, open(out, 'w'), indent=1); print(json.dumps({k: res[k] for k in ('level', 'size', 'tier', 'percent', 'accuracy', 'damage', 'win', 'why')}))
