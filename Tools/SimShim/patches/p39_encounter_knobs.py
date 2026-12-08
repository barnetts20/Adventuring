#!/usr/bin/env python3
"""p39: encounter tuning knobs for the balance sweep (overworld thread, 2026-11-29). Idempotent.

FSimCampaignRules gains EliteHPPercent, BossHPPercent, LeaderHPPercentBySize, RegularHPPercentBySize, bExactEnemyBudget, the to-hit and damage by-size tables, EnemyAccuracyBonus and EnemyDamageBonus, all defaulting to
today's behaviour. ApplyToFight applies them after ScaleEnemiesToParty, in the same HP pass as EnemyHPPercent.
No signature changes."""
import sys, os

root = sys.argv[1]

def load(rel):
    p = os.path.join(root, rel)
    s = open(p, newline='').read()
    return p, s.replace('\r\n', '\n'), '\r\n' in s

def save(p, s, crlf):
    if crlf:
        s = s.replace('\n', '\r\n')
    open(p, 'w', newline='').write(s)

# ---- header ----
hp, h, hcrlf = load('Source/AdventuringSim/Public/SimCampaign.h')
if 'LeaderHPPercentBySize' in h:
    print('p39: header already applied')
else:
    anchor = '\tint32 PartySize = 0;\n};'
    if anchor not in h:
        sys.exit('p39: header anchor not found')
    h = h.replace(anchor, '''\tint32 PartySize = 0;

\t/**
\t * Encounter tuning by tier (balance sweep, 2026-11-29). Elite and Boss units' max HP as a percent, applied on top of
\t * EnemyHPPercent. Elites and bosses don't multiply with the party the way regular enemies do, so
\t * LeaderHPPercentBySize scales them by party size as well: index = PartySize (0 counts as 4), missing or 0 = 100.
\t */
\tint32 EliteHPPercent = 100;
\tint32 BossHPPercent = 100;
\tTArray<int32> LeaderHPPercentBySize;
\t/** Regular (Standard and Minion) enemies' max HP percent by party size, on top of EnemyHPPercent; same indexing. */
\tTArray<int32> RegularHPPercentBySize;
\t/**
\t * Regular enemies come in whole units, and ScaleEnemiesToParty copies the first-placed (often the strongest) and cuts
\t * the last-placed, so the built fight can miss the budget. True scales the regular enemies' max HP so their total is
\t * the scenario's regular HP x PartySize / 4.
\t */
\tbool bExactEnemyBudget = false;
\t/**
\t * To-hit (Stats.Accuracy) and flat damage (Stats.DamageBonus) added by party size, for regular enemies and for elites and
\t * bosses. HP alone can't fix a boss against 3 heroes: it still acts as often and focuses fewer targets. Same indexing.
\t */
\tTArray<int32> RegularAccuracyBySize;
\tTArray<int32> RegularDamageBySize;
\tTArray<int32> LeaderAccuracyBySize;
\tTArray<int32> LeaderDamageBySize;
\t/** Added to every enemy's to-hit (Stats.Accuracy) and flat damage bonus (Stats.DamageBonus). Per-encounter tuning sets these. */
\tint32 EnemyAccuracyBonus = 0;
\tint32 EnemyDamageBonus = 0;
};''', 1)
    save(hp, h, hcrlf)
    print('p39: header applied')

# ---- source ----
cp, c, ccrlf = load('Source/AdventuringSim/Private/SimCampaign.cpp')
if 'LeaderHPPercentBySize' in c:
    print('p39: source already applied')
else:
    old_scale = '''\t\tif (!ScaleEnemiesToParty(State, Rules.PartySize, OutError))
\t\t{
\t\t\treturn false;
\t\t}
\t\tif (Rules.EnemyHPPercent != 100)
\t\t{
\t\t\tfor (FSimUnit& Unit : State.Units)
\t\t\t{
\t\t\t\tif (Unit.Team == ESimTeam::Enemy)
\t\t\t\t{
\t\t\t\t\tUnit.Stats.MaxHP = FMath::Max(1, (Unit.Stats.MaxHP * FMath::Max(1, Rules.EnemyHPPercent) + 50) / 100);
\t\t\t\t\tUnit.HP = FMath::Min(Unit.HP, Unit.Stats.MaxHP);
\t\t\t\t}
\t\t\t}
\t\t}
'''
    if old_scale not in c:
        sys.exit('p39: ApplyToFight anchor not found')
    new_scale = '''\t\tint64 RegularHPBefore = 0;
\t\tfor (const FSimUnit& Unit : State.Units)
\t\t{
\t\t\tRegularHPBefore += IsRegularEnemy(Unit) ? Unit.Stats.MaxHP : 0;
\t\t}
\t\tif (!ScaleEnemiesToParty(State, Rules.PartySize, OutError))
\t\t{
\t\t\treturn false;
\t\t}
\t\t// Per-tier max HP, in hundredths of a percent so the factors multiply without early rounding.
\t\tconst int32 SizeForTable = Rules.PartySize > 0 ? Rules.PartySize : 4;
\t\tconst int32 LeaderBySize = Rules.LeaderHPPercentBySize.IsValidIndex(SizeForTable) && Rules.LeaderHPPercentBySize[SizeForTable] > 0
\t\t\t? Rules.LeaderHPPercentBySize[SizeForTable] : 100;
\t\tconst int32 RegularBySize = Rules.RegularHPPercentBySize.IsValidIndex(SizeForTable) && Rules.RegularHPPercentBySize[SizeForTable] > 0
\t\t\t? Rules.RegularHPPercentBySize[SizeForTable] : 100;
\t\tint64 RegularScale = 100LL * RegularBySize;
\t\tif (Rules.bExactEnemyBudget && Rules.PartySize > 0 && RegularHPBefore > 0)
\t\t{
\t\t\tint64 RegularHPBuilt = 0;
\t\t\tfor (const FSimUnit& Unit : State.Units)
\t\t\t{
\t\t\t\tRegularHPBuilt += IsRegularEnemy(Unit) ? Unit.Stats.MaxHP : 0;
\t\t\t}
\t\t\tif (RegularHPBuilt > 0)
\t\t\t{
\t\t\t\t// Budget / built, by total HP: the copies or cuts land on particular units, so a count alone can miss by a strong unit.
\t\t\t\tRegularScale = RegularScale * (100LL * RegularHPBefore * Rules.PartySize + 2LL * RegularHPBuilt) / (400LL * RegularHPBuilt);
\t\t\t}
\t\t}
\t\tfor (FSimUnit& Unit : State.Units)
\t\t{
\t\t\tif (Unit.Team != ESimTeam::Enemy)
\t\t\t{
\t\t\t\tcontinue;
\t\t\t}
\t\t\tconst bool bLeader = Unit.Tier == ESimTier::Elite || Unit.Tier == ESimTier::Boss;
\t\t\tconst auto BySize = [SizeForTable](const TArray<int32>& Table) { return Table.IsValidIndex(SizeForTable) ? Table[SizeForTable] : 0; };
\t\t\tUnit.Stats.Accuracy += Rules.EnemyAccuracyBonus + BySize(bLeader ? Rules.LeaderAccuracyBySize : Rules.RegularAccuracyBySize);
\t\t\tUnit.Stats.DamageBonus += Rules.EnemyDamageBonus + BySize(bLeader ? Rules.LeaderDamageBySize : Rules.RegularDamageBySize);
\t\t\tint64 Scale = 100LL * FMath::Max(1, Rules.EnemyHPPercent);
\t\t\tif (Unit.Tier == ESimTier::Elite)
\t\t\t{
\t\t\t\tScale = Scale * FMath::Max(1, Rules.EliteHPPercent) / 100 * LeaderBySize / 100;
\t\t\t}
\t\t\telse if (Unit.Tier == ESimTier::Boss)
\t\t\t{
\t\t\t\tScale = Scale * FMath::Max(1, Rules.BossHPPercent) / 100 * LeaderBySize / 100;
\t\t\t}
\t\t\telse if (IsRegularEnemy(Unit))
\t\t\t{
\t\t\t\tScale = Scale * RegularScale / 10000;
\t\t\t}
\t\t\tif (Scale != 10000)
\t\t\t{
\t\t\t\tconst bool bWasFull = Unit.HP >= Unit.Stats.MaxHP;
\t\t\t\tUnit.Stats.MaxHP = FMath::Max(1, static_cast<int32>((Unit.Stats.MaxHP * Scale + 5000) / 10000));
\t\t\t\tUnit.HP = bWasFull ? Unit.Stats.MaxHP : FMath::Min(Unit.HP, Unit.Stats.MaxHP);
\t\t\t}
\t\t}
'''
    c = c.replace(old_scale, new_scale, 1)
    save(cp, c, ccrlf)
    print('p39: source applied')
