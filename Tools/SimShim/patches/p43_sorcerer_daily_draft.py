#!/usr/bin/env python3
"""p43: the Sorcerer drafts its deck once a day (Sam, 2026-11-29). Idempotent.
A Wild Magic hero (Wild Sorcerer, Godtouched) used to fight every battle with its whole open pool as its deck, so card
exhaustion barely touched it. Now ApplyToFight drafts SorcererDraftSize distinct cards from that pool, weighted by the
pool's copies (rarity and Luck), seeded by the party seed, the day and the hero. The same draft holds all day, its played
cards exhaust as anyone's do, and the next long rest (Camp: a new day) drafts a fresh deck. 0 keeps the old open pool."""
import sys, os
root = sys.argv[1]
h = os.path.join(root, 'Source/AdventuringSim/Public/SimCampaign.h')
c = os.path.join(root, 'Source/AdventuringSim/Private/SimCampaign.cpp')
def load(p):
    s = open(p, newline='').read(); return s.replace('\r\n', '\n'), '\r\n' in s
def save(p, s, crlf):
    open(p, 'w', newline='').write(s.replace('\n', '\r\n') if crlf else s)
hs, hcrlf = load(h); cs, ccrlf = load(c)
if 'SorcererDraftSize' in hs:
    print('p43: already applied'); sys.exit(0)
old = '''\tbool bExhaustCards = true;
\tint32 ShortRestRestoreSides = 4;
'''
if old not in hs:
    sys.exit('p43: SimCampaign.h anchor not found')
hs = hs.replace(old, old + '''
\t/**
\t * Sorcerer daily draft (Sam, 2026-11-29): a Wild Magic hero (Wild Sorcerer, Godtouched) fights with this many distinct
\t * cards drafted from its open pool (weighted by the pool's copies), the same draft all day, a fresh one after each camp.
\t * 0 = the old behaviour, the whole pool as the deck every fight (exhaustion barely touches it).
\t */
\tint32 SorcererDraftSize = 25;
''', 1)
old = '''\t\t\tif (Rules.bExhaustCards)
\t\t\t{
\t\t\t\t// Out of the deck before StartCombat shuffles it into the draw pile.'''
if old not in cs:
    sys.exit('p43: ApplyToFight exhaustion anchor not found')
cs = cs.replace(old, '''\t\t\tif (Rules.SorcererDraftSize > 0 && Unit.Path == ESimPath::WildMagic && Unit.Deck.Num() > 0)
\t\t\t{
\t\t\t\tUnit.Deck = DraftSorcererDeck(Unit.Deck, Rules.SorcererDraftSize, Party.Seed, Party.Day, static_cast<int32>(&Hero - Party.Heroes.GetData()));
\t\t\t}
''' + old, 1)
old = '''\tbool ApplyToFight(const FSimPartyState& Party, const FSimCampaignRules& Rules, FSimState& State, FString& OutError)
\t{'''
if old not in cs:
    sys.exit('p43: ApplyToFight anchor not found')
cs = cs.replace(old, '''\t/**
\t * The day's draft from a Wild Magic open pool (copies weight the odds): Size distinct cards, picked without replacement,
\t * in pool order. Deterministic in (party seed, day, hero slot), so every fight of a day sees the same deck.
\t */
\tstatic TArray<FName> DraftSorcererDeck(const TArray<FName>& Pool, int32 Size, uint64 PartySeed, int32 Day, int32 HeroSlot)
\t{
\t\tTArray<FName> Ids;
\t\tTArray<int32> Weights;
\t\tfor (const FName Id : Pool)
\t\t{
\t\t\tconst int32 Found = Ids.IndexOfByKey(Id);
\t\t\tif (Found == INDEX_NONE)
\t\t\t{
\t\t\t\tIds.Add(Id);
\t\t\t\tWeights.Add(1);
\t\t\t}
\t\t\telse
\t\t\t{
\t\t\t\tWeights[Found]++;
\t\t\t}
\t\t}
\t\tif (Ids.Num() <= Size)
\t\t{
\t\t\treturn Ids;
\t\t}
\t\tFSimRng Rng(PartySeed * 7919 + static_cast<uint64>(FMath::Max(0, Day)) * 131 + static_cast<uint64>(HeroSlot), 103);
\t\tTArray<bool> Picked;
\t\tPicked.Init(false, Ids.Num());
\t\tint32 Total = 0;
\t\tfor (const int32 Weight : Weights)
\t\t{
\t\t\tTotal += Weight;
\t\t}
\t\tfor (int32 Pick = 0; Pick < Size && Total > 0; ++Pick)
\t\t{
\t\t\tint32 Roll = Rng.RangeInclusive(1, Total);
\t\t\tfor (int32 Index = 0; Index < Ids.Num(); ++Index)
\t\t\t{
\t\t\t\tif (Picked[Index])
\t\t\t\t{
\t\t\t\t\tcontinue;
\t\t\t\t}
\t\t\t\tRoll -= Weights[Index];
\t\t\t\tif (Roll <= 0)
\t\t\t\t{
\t\t\t\t\tPicked[Index] = true;
\t\t\t\t\tTotal -= Weights[Index];
\t\t\t\t\tbreak;
\t\t\t\t}
\t\t\t}
\t\t}
\t\tTArray<FName> Out;
\t\tfor (int32 Index = 0; Index < Ids.Num(); ++Index)
\t\t{
\t\t\tif (Picked[Index])
\t\t\t{
\t\t\t\tOut.Add(Ids[Index]);
\t\t\t}
\t\t}
\t\treturn Out;
\t}

''' + old, 1)
save(h, hs, hcrlf); save(c, cs, ccrlf)
print('p43: applied')
