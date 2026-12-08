# SimData

Content for the headless combat sim, stored as JSON so it diffs cleanly in git.
The sim reads this folder from the project directory at runtime
(`FPaths::ProjectDir() / TEXT("SimData")`) through `FSimContentLoader`.
Field names are camelCase. Every load error names its file and entry id.

| File | Holds |
| --- | --- |
| `weapons.json` | Damage range (`"1-8"`, rolled uniformly; any real numbers), tags (Light, Finesse, Heavy, TwoHanded, Versatile, Reach, Thrown, Ranged, Shield, Loading), range in metres, piercing, shield armor bonus, and `arc` (the melee sweep in degrees; default Heavy 120, Light 70, Reach 0 = a thrust, others 90). A Light melee main hand with a Light `offHand` adds one off-hand swing to the basic attack (off-hand damage plus the damage modifier, no path bonus). Bows sit a step below the matching melee weapon (shortbow 1-4, longbow 1-6). Reach weapons reach 3 m. |
| `armor.json` | Category, Armor, Evasion adjustment, initiative penalty and `movePenalty` in metres |
| `classes.json` | Governing attribute, base HP, HP growth, resource pool (max, start, regen per turn), class reactions, `basicActions` (card ids from the `basic` pool every member can use on its turn), and `baseDeck` (the class's 25 numbered Common cards, slot 1 first; see Deck slots) |
| `cards.json` | Card frames and effect primitives (see below) |
| `races.json` | Size, speed in metres (9 for Medium, 7.5 for Small), +2 / +1 (or `flexibleBonus` for humans), trait id |
| `units.json` | Hero presets (class + race + point-buy scores before race) and monsters (tier + governing attribute, optional stat overrides). Monsters list a `deck` of card ids; a hero with no `deck` takes its class's `baseDeck` with `deckSwaps` (subclass alternates) swapped in, and optional `deckTiers` (`{ "sunder": "Rare" }`) |
| `scenarios.json` | ASCII map, unit placements, optional `drawInterval` (default 2) and `encounter` (Standard, Elite or Boss, for the harness targets) |

## Units of measure

Combat is gridless (Sam, 2026-12-01): positions, ranges, areas, speeds and distances are metres, and every range is
edge to edge (from the edge of one unit's circle to the edge of the other's: Small 0.35 m radius, Medium 0.4, Large 0.6).
Melee reach is 1.5 m, Reach weapons 3 m. One old tile is 1.5 m, so content converted from tiles reads 1.5, 3, 4.5, 6...
but any real number works, and the card generator rolls distances and areas in between. Damage, healing and Guard are
ranges (`"3-18"`), rolled uniformly; hit and crit chances are percentages, and conditions read a percentile roll.

## Map legend

Scenario maps are still drawn as ASCII, one character per 1.5 m square of ground. The square is only the ground's
type: units stand anywhere on it.

```
.  open            #  wall (blocks movement and sight)
c  low wall        ~  difficult terrain (each metre costs 2)
^  high ground (1.5 m up)
```

Placements use `"at": [x, y]`, where x is the column and y the row (row 0 is the top line); the unit starts at the
centre of that square. Any fight can be moved onto generated ground instead (`SimTerrainGen`: wilds, cave, ruin; the
greybox's `?Terrain=` and the harness's `-Terrain=`), which uses wall segments, solid shapes and a heightfield.

## Formulas

Derived numbers (HP, Evasion, accuracy, speed, initiative, crit range) come from
`Source/AdventuringSim/Public/SimFormulas.h`. Monsters can override any of them
with `maxHP`, `armorValue`, `evasion`, `accuracy` or `speed`.

## Collision combat

There is no hit roll (Sam, 2026-12-01). Every attack is traced, and whatever it touches is struck:

- **Shots** (bows, crossbows, ranged spells, Fireball's throw) fly from the shooter's centre, bent by an aim error.
  The error is set from accuracy so a 0.4 m target 6 m away is struck as often as the old hit chance against Evasion
  12; closer, bigger targets are easier, further ones harder. A bow is steadier the longer its range (a longbow is as
  sure at 9 m as a shortbow at 6 m). A shot strikes the first unit on its line, friend or foe, and stops at walls; low
  cover in front of a unit stops half the shots that reach it. A miss flies on to 1.5 x range.
- **Swings** sweep the weapon's `arc` in from one side (the side that meets the target first when one is clear) and
  strike the first unit the blade meets within reach, so a crowded swing can clip an ally. Reach weapons thrust in a
  straight line. Situational accuracy (Marked, flanking, Exposed...) changes melee damage by 5% a point (50% to 150%).
- **The percentile roll** now only decides the crit. Effects that read the roll (`RollAtLeast`) still work.
- **Evasion is a jink.** As a blow comes in, its target slips its body a random way, a uniform distance up to 0.1 m for
  each point of Evasion above 8 (half while Rooted; none while Stunned or Asleep, or against a Hidden attacker). The
  attacker aimed at where it stood: the shot or blade meets the body where it went, or misses it. Light armor and
  Agility keep their worth this way. Armor, Guard and reactions (Dodge, Parry, Shield, Shield of Faith, Read the Field
  and the rest) cut the damage of a blow that connects.
- Each trace is a `Traced` event (kind Shot, Pellet, Lob, Shrapnel, Swing, Thrust, Arc, Burst, Jink) with its start, end and
  what it struck; the greybox draws them and the harness log prints them.

## Cards

A card is a frame plus a list of effects, applied in order:

```json
{
  "id": "shield_bash", "name": "Shield Bash", "pool": "warrior", "slot": "Primary",
  "resource": "Fury", "cost": 0, "requires": ["Shield"],
  "target": "Enemy", "range": "melee", "tags": ["Attack", "Melee"],
  "effects": [
    { "type": "Attack" },
    { "type": "Push", "distance": 1.5, "if": { "type": "OnHit" } },
    { "type": "ApplyStatus", "status": "Stunned", "duration": 1, "if": { "type": "RollAtLeast", "value": 81 } }
  ]
}
```

| Field | Values |
| --- | --- |
| `slot` | Quick, Primary, Bonus, Reaction (reaction cards also need `reaction`, see below) |
| `rarity` | Common (default), Uncommon, Rare, Legendary |
| `number` | Deck slot, 1 to 25, for class cards. Alternates share the number of the slot they replace |
| `variantOf` | A hand-written tier: the Common card it replaces when its slot reaches this card's `rarity` (Challenging Roar is Provoke's Uncommon) |
| `pool` | warrior, rogue, magus, cleric, monster, global, path (Fury action effects such as `taunting_throw`, never dealt), or basic (class basic actions such as `arcane_ward`, listed in `classes.json` `basicActions`, never dealt) |
| `target` | Self, Enemy, Ally, AllyOrSelf, Tile |
| `range` | `"weapon"` (default), `"melee"` (1.5 m), or metres, edge to edge (needs line of sight beyond melee) |
| `requires` | Weapon tags; any one on the main or off hand will do |
| `delivery` | How the card reaches what it touches (a swing, a shot, a throw, a bolt, a seek, a nova, a sweep, a lob, a spray, a strike from above), see "Delivery" below |
| effect `type` | Attack, Damage, Heal, Guard, ApplyStatus, RemoveStatus, Move, Push, Pull, Draw, GainResource, CreateTerrain |
| effect `who` | Target (default), Self, EnemiesNearTarget, EnemiesNearSelf, AlliesNearSelf, Arc; `radius` (metres, from the target unit's edge or the aimed point to each unit's edge) sizes the groups. On a delivered card, `Target` means whatever the delivery strikes; the enemy groups are kept only where a delivery can't say it (Earthbreaker's splash, Heroic Leap's landing, Sanctuary around an ally) |
| `if` `type` | Always, OnHit, OnMiss, OnCrit, RollAtLeast (`value`, on the attack's percentile roll: 81 is the top 20%), TargetHasStatus / TargetLacksStatus (`status`), TargetBloodied |
| statuses | Taunted, Marked, Hidden, Poisoned, Slowed, Rooted, Stunned, Silenced, Exposed, Asleep, Polymorphed, Dazzled, Sapped, Images, Hasted, Charmed, Frostbitten, Confused, Emboldened (+2 accuracy) |

Attack fields: `weapon` ([W] multiples of the weapon's damage range, default 1), `value` (an extra range such as
`"2-12"`, or a flat number), `step` (the range one step adds when something scales the card: the Uncommon line, a Wild
Surge, cantrips by level; default from `value`), `accuracy` (steadier aim, or 5% more melee damage, a point), `piercing`, `addModifier` (default
true), `halfDamage`, `valueAddModifier` (the extra range adds the damage modifier again, as on Backstab). An Attack with
`weapon` 0, no `value` and `addModifier` false is a pure attack roll that deals no damage, for control spells such as
Paralyze. Damage, Heal and Guard use `value` plus the modifier only when `addModifier` is true. The old names
`weaponDice`, `dice` and `diceAddModifier` still load (`"2d6"` reads as 2-12 with a step of 1-6). Move uses `distance`
(metres), `jump` and `noProvoke`; Push and Pull use `distance` (metres; a push stopped short by a wall or a unit leaves
the shortfall for Kinetic Momentum); ApplyStatus uses `status`, `duration` (the target's turns) and `magnitude`
(Poisoned damage); Draw and GainResource use `amount`; CreateTerrain uses `terrain`, `radius` (metres; every 1.5 m
square of ground the circle reaches) and `duration` (rounds).

OnHit, OnMiss, OnCrit and RollAtLeast read the card's earlier Attack on the same target; effects on
Self or AlliesNearSelf read whether any of the card's attacks hit.

### Delivery

Every attack and area card names how it reaches what it touches (Sam, 2026-12-01: "the different damage and area
targeting types give us additional ways to differentiate cards"). Its `Target` effects land on whatever the delivery
strikes: an Attack or Damage once per strike, scaled by that strike's share; other effects once per unit struck. An
Attack that a delivery lands has no roll of its own (the delivery decided contact); its accuracy still moves the
crit. A `Chain` starts from the first unit struck.

**Areas take friends too** unless the delivery is `"selective": true` (holy light, support, taunts and war cries):
then the caster's side is neither struck nor in the way. The AI weighs damage to its own side at 1.5 x.

| `kind` | Aimed at | What it does |
| --- | --- | --- |
| `Swing` | an enemy (melee) | The basic weapon blow: the blade sweeps in and meets the first body (see collision combat). Not sampled; behaves as before |
| `Shot` | an enemy (needs `requires: Ranged`) | A ranged weapon's shot, like a basic shot |
| `Throw` | an enemy | A thrown weapon or object: a straight line with a shortbow's aim error x `ThrownSpread` (see below) |
| `Bolt` | an enemy or a point | A straight spell shot. A plain Bolt at an enemy is the old spell attack; with `pierce`, `burst` or `falloff` it is aimed and sampled |
| `Seek` | an enemy | Homes in: reaches the unit it is cast at if the caster can see it, whatever stands between. With a `burst` it blooms on that unit |
| `Nova` | Self | Out from the caster. With a `burst`: everyone within that of the caster's edge with a clear line (half past half way). Without: a spin at the weapon's reach, everyone around at full weight, each able to slip it |
| `Sweep` | an enemy (melee) | The weapon swept through `arc` degrees (default the weapon's swing) centred on the target: everyone in reach inside it, each able to slip it |
| `Lob` | a point | Arcs over units and low walls and comes down near the aim; stops against a wall |
| `Spray` | an enemy or a point | Pellets fanned across a cone; each strikes the first body in its way |
| `Drop` | a point | Straight down near the aim; nothing in between stops it. With `strikes` and `area`, a storm |

```json
"delivery": { "kind": "Swing" }
"delivery": { "kind": "Sweep", "arc": 180 }
"delivery": { "kind": "Nova" }
"delivery": { "kind": "Nova", "burst": 4.5, "selective": true }
"delivery": { "kind": "Seek", "burst": 2 }
"delivery": { "kind": "Bolt", "burst": 2, "selective": true }
"delivery": { "kind": "Lob", "spread": 1.5, "burst": 3 }
"delivery": { "kind": "Spray", "pellets": 6, "cone": 40, "falloff": 6 }
"delivery": { "kind": "Lob", "burst": 2, "shrapnel": 10, "shrapnelRange": 6 }
"delivery": { "kind": "Drop", "burst": 1.5, "selective": true }
"delivery": { "kind": "Drop", "strikes": 10, "area": 2.5, "burst": 0.6 }
```

| Field | Meaning |
| --- | --- |
| `spread` | Multiplies the caster's aim error (default 1; 0 is dead on) |
| `pellets`, `cone` | Spray: how many pellets and the cone's full width in degrees. All pellets share one aim error |
| `burst` | Metres: a blast where it stops (a Nova: out from the caster's edge; a Seek: on its mark). Full share within half the radius, half beyond; it needs a clear line from the centre |
| `pierce` | Bolt: units it passes through after the first |
| `falloff` | Percent of damage lost per metre flown |
| `shrapnel`, `shrapnelRange` | Fragments flung evenly from the blast (random rotation), each striking the first unit it meets for 33% |
| `strikes`, `area` | Drop: a storm. `strikes` (1-32) come down, each uniformly within `area` metres of where the storm settled; each strikes whoever stands under it, or bursts if it has a `burst` |
| `arc` | Sweep: its width in degrees (above 0, up to 360) |
| `selective` | Only the caster's enemies are struck; its own side is spared and never in the way |

Cards with no `delivery`: movement, self buffs, heals and support on allies, reactions, short-range utilities with no
damage (Shove, Feint, Provoke, Distract ...), and weapon attacks that work with either kind of weapon (Quick Strike,
Hamstring: a swing with a melee weapon, a shot with a bow).

A Lob that meets a wall on the way comes down against it; one that lands on a unit without a `burst` strikes that unit.
A Bolt or Spray aimed at a unit (the card's target, or the body nearest the aim point, within 0.75 m) meets Evasion like
any shot: that unit jinks as it comes in, unless the caster is Hidden. A Sweep or a spin lets every body it could reach
jink. Lobs, blasts, Seeks and Drops don't care where a body slips to. A Drop settles around the aim point as far off as
a Lob would (the error grows with the distance) and never leaves the board.

The per-card list (which card got which delivery, and why) is `SimData/CardDeliveries.md`.

**Thrown attacks.** An attack card tagged `Ranged` that isn't a `Spell` (Javelin, Throwing Knife, Hurl Weapon, Bola),
used by someone without a ranged weapon, is a throw: traced as a straight line like a shot (trace kind `Throw`), with
the aim error of a shortbow times `ThrownSpread` (1.25). It is not a melee blow: no Parry, Fury, sneak damage or Smite,
and it takes the ranged-while-engaged penalty. With a ranged weapon in hand the same card is an ordinary shot.

**Shooter AI.** A unit with a ranged weapon that hasn't moved looks over the tiles its movement reaches for a better
basic shot (closer, out of cover's shadow, a clear line past bodies) and walks there first when the shot is worth
1.2 x the one from where it stands plus 0.5 HP (1.6 x the Steadied shot for a Marksman who could Steady). It never
ends next to an enemy, nor nearer the nearest one than 6 m unless it already stands nearer.
The aim preview (`SimDelivery::Preview`) samples casts on a private stream, so it never moves the fight's dice; the AI
judges aimed cards with it, weighing damage to its own side at 1.5 x.

## Deck slots

Player decks (the greybox deck manager, `SimDeckBuild`) follow the same slot rule: 25 slots, a card goes only in
the slot of its number or the slot an owned copy mutated into, every class Common is available, and cards above
Common come from the collection (`FSimOwnedCard`: a card id, instance ids included, plus a mutated slot or 0).

Each class has a 25-card base deck (`baseDeck` in `classes.json`): one Common per slot, numbered 1 to 25,
banded by role (1-10 offense, 11-14 mobility, 15-18 control, 19-22 defense and support, 23-25 utility). A
deck always holds one card per slot. Each class pool (Warrior, Rogue, Cleric, Magus) has 100 Commons, four per
slot: the base deck's card and three alternates, usually one leaning to each subclass and one neutral.
Alternates (same `number`, same class) replace the slot's card, and each subclass's default deck is the base
deck with its `deckSwaps` (Guardian: Shield Bash, Shield Advance, Hold the Line, Defiant Stand, Shield Wall;
Assassin: blade cards that need Light or Finesse; Marksman: bow cards that need Ranged; Mender: spells with
healing riders; Zealot: smites; Evoker: blasts; Enchanter: binding spells). The rogue base deck uses only
cards any weapon can play, so both rogues can fall back on it. The Sorcerer still draws from the whole Magus
pool (`WildMagicCopies`), now 100 Commons plus Ice Storm (Rare Blizzard) and Meteor (Legendary Fireball). A slot
mutation, written `card@N` in `deckSwaps` (`"cleave@4"`), puts a card into slot N instead of its own, inside the
same role band (`SimFormulas::SlotBand`; `cleave@13` is refused), so a
deck can hold two similar cards or two copies of one; each copy is its own card with its own tier.

Every slot plays at a tier: Common, Uncommon, Rare or Legendary. A hand-written tier (`variantOf`) takes
the slot outright. Otherwise the card is a generated instance (`SimCardGen`) whose id carries its rolls,
`base~tier.quality.seed` (`sunder~2.14.3071`); `FSimContent::FindCard` builds it on first use, so decks, hands
and saves hold it like any card id, and an instance id works anywhere a card id does (`deck`, `deckSwaps`).
Rarity stacks: each tier keeps every line below it and adds one rules line (`FSimCardDef::TierLines`), so a
generated Legendary shows four: the Common's text, then the Uncommon, Rare and Legendary lines.

| Tier | Line it adds | Variance |
|---|---|---|
| Uncommon | Numbers: 0.8 to 1.3 steps of the card's range plus 0 to 1.5 flat by quality; pushes, pulls and moves go 1.2 to 2.6 m further; no ranges: +1 turn or resource, +2 at quality 86+ | quality: a percentile roll + 5 per point of Luck |
| Rare | One structural modifier from 18 (on-hit status, Poisoned, +to hit, wider area by 1 to 2 m, a bolt that arcs, 3 to 4.5 m more range, cost...) | seed: which one, and where in its band (distances and areas anywhere between the ends; whole-number values 30% the stronger one) |
| Legendary | One transformative modifier from 9 (sweep, second strike, execute, free, spread, communal, leech, cataclysm, rally) plus flavor text | seed, as Rare |

The modifiers name the card: Keen Sunder (Rare), Keen Sunder of the Sweep (Legendary). A Legendary over a
hand-written Rare adds only its own line. Packs and chests are `SimBooster`.
Tiers unlock by hero level: Commons only at 1, Uncommon from 2, Rare from 5, Legendary from 11
(`SimFormulas::MaxCardTier`); a card owned above that plays with only its unlocked lines (a Legendary Provoke
is Provoke at level 1 and Challenging Roar at 2; a Legendary instance at level 5 is the Rare with the same lines).

The creation roll (`FSimUnitFactory::RollStartingDeck`) first lets each slot swap to another card for that
slot (same class and number, usable with the hero's gear; the subclass's own card weighs
`DeckRollKeepWeight` = 2 against 1 for each other), then rolls one drop per slot (`RollDeckTiers`,
`SimCardGen::RollDrop`): tier from a percentile roll + 5 per point of Luck (Uncommon at 46+, Rare at 86+, Legendary on
a roll over 95 with Luck +2), quality (a percentile roll + 5 per Luck), and a rider seed. A drop mutates 1 time in 100 (`DropMutationPercent`): the slot
takes a Common from another slot of its band. The Sorcerer rolls every copy in its open pool (no mutation). The sim's preset heroes stay Common unless
`deckTiers` says otherwise. Monsters keep plain `deck` lists.

## Reactions

Every unit gets one reaction a round. It refreshes at the start of the round and is spent on other units' turns.
Reactions come from three places: every melee unit's opportunity attack, `reactions` lists on classes and
unit templates (always available), and Reaction-slot cards in hand (paid for and discarded when used).

| Reaction | Source | Window | Effect |
| --- | --- | --- | --- |
| OpportunityAttack | any melee weapon | an enemy leaves your reach | basic attack |
| Dodge | rogue class | a blow connects with you | reduce the damage by proficiency + Agility modifier + 1 (min 1) |
| Shield | magus class | a blow connects with you, with Mana, not Silenced and no ward up | a ward of proficiency + governing modifier + 2 that cuts every hit until the start of your next turn |
| Parry | warrior class | you are hit in melee | reduce the damage by proficiency + governing modifier (min 1) |
| ProtectiveInstinct | Guardian path | you or an adjacent ally is hit | a percentile roll against the attack's roll, shifted 5 a point by the accuracy gap; win and you take the hit at half damage, Taunt the attacker (if it wasn't aimed at you) and counter with a basic attack (no damage bonus) |
| Intercept | `intercept` card | an adjacent ally is hit | take the hit instead; the attacker is Taunted by you for 2 |
| ShieldOfFaith | cleric class | you or an adjacent ally is hit, not Silenced; a Mender only once the target is bloodied (it keeps its reaction for Answered Prayer) | reduce the damage by proficiency + governing modifier (min 1) |
| WardingPrayer | Mender path | a hit takes an ally within 9 m (or you) from above half HP to half or below (window `AllyWounded`) | cast a heal card from hand at them (it reaches only as far as the card does), or `mending_word`, paying its Faith but no slot; Mending Word goes back to the path, not the discard pile |
| Forewarn | Oracle path | before a blow by an ally at an enemy, or by an enemy at an ally, within 9 m of the Oracle (window `AttackRolled`; not Silenced; needs an omen) | spend the lowest omen: the blow (jink, trace, crit roll and damage) is made 1 more time (2 from level 6, 3 from level 11) and the making best for the Oracle's side is kept: least damage to its side, a miss best of all; most damage to the other side |
| Overwatch | `overwatch` card | an enemy moves into your range and sight | the card's Attack effect |

```json
{ "id": "intercept", "pool": "warrior", "slot": "Reaction", "reaction": "Intercept", "target": "Ally", "effects": [] }
```

Each window becomes a decision for the reacting unit's controller (the player's UI, or the AI). In the sim,
`SimCombat::ApplyCommandEx` returns `NeedsDecision` with the options; resubmit the command with the answer
appended to `ReactionAnswers` (an option index, or -1 to pass). The plain `ApplyCommand` takes the first
option every time.

## Class resources and paths

Class resource fields (`classes.json`): `resource`, `resourceMax` (plus the governing modifier when
`resourceMaxAddsModifier`), `resourceStart` (-1 = full), `resourcePerTurn`, `resourceOnMeleeHit` and
`resourceOnDamaged`, `resourceMaxModifierScale` (how many times the modifier adds, default 1),
`resourceOnAllyDamaged` and `resourceOnSupport`. Warrior Fury: cap 8 + Might, starts at 0, +2 when the
Warrior lands melee damage and +1 when it takes damage (Guard counts). Rogue Energy: cap 3 + Agility,
starts full, +2 a turn. Magus Mana: cap 6 + 2 x Wits, starts full, +1 a turn. Cleric Faith: cap 6 + Spirit,
starts at 2, +1 when the Cleric or an ally within 9 m takes damage (at most 3 a round), and +1 once per
card when it heals or Guards someone else.

Class basic actions (`basicActions` in `classes.json`) are `"pool": "basic"` cards a unit can use every turn
without holding them: the `BasicAction` command pays the cost and uses the card's slot, but never touches the
hand or discard pile and doesn't count as a card play in the Report. Silenced only blocks a `Spell` one. The
Magus has Arcane Ward (bonus, 1 Mana: Guard 1-6 + Wits until your next turn) and Focus (quick: +1 Mana). The
AI Focuses as soon as it has room for the Mana, and wards before ending its turn when an enemy is within 12
m and it still has 1 Mana left for Shield.

Cards tagged `Spell` are spell attacks: never melee whatever the caster holds (no Parry, Fury or melee path
bonuses), they can be in cover, and they take the ranged-while-engaged penalty.

Heroes pick a `path` in `units.json`; each bends one rule:

| Path | Rule |
| --- | --- |
| RecklessImpulse | On the first turn of a fight, and for cards drawn since the last turn, a primary card can be played as a bonus action once the primary slot is used |
| ProtectiveInstinct | Grants the Protective Instinct reaction |
| ExploitOpening | Once per turn, a melee hit on an enemy with an opening adds sneak damage: 2-12, 3-18 from level 5, 4-24 from level 11, +1-6 more from Hidden (opening: an ally of yours is adjacent to it, you were Hidden, it hasn't acted yet, or you are behind it). Starts every fight Hidden until it attacks; a melee kill hides it again until the end of its next turn |
| SteadyAim | Once per turn, a ranged hit deals +1[W] if you haven't moved this turn or stand higher than the target. Grants the Steady basic action (`steady`): before moving, give up the whole move for the turn; the aim error of your shots and aimed cards is 40% (`SteadiedSpreadScale`) until you move or the turn ends. No action slot. The AI Steadies when it can already shoot an enemy from where it stands and nobody is next to it |
| Forewarn | Grants the Forewarn reaction and the Augury basic action; omens (1-100) are read each round and fuel Forewarn and Twist of Fate |
| Overchannel | Once per turn, a damage spell played from hand can take extra Mana (the command's `Empower`): one more damage die per point on each of its Attack and Damage rolls, up to 1 (2 from level 5, 3 from level 11) and the Mana left after the cost; the AI keeps 1 Mana back for Shield |
| BindingWeave | When an enemy starts its turn under your control (Slowed, Rooted, Stunned, Silenced, Marked, Asleep, Polymorphed, Dazzled, Sapped, Charmed, Confused), draw a card (once per enemy turn, at most 2 a round). +2 cards in the opening hand; spells that hit also Slow for 1 turn. Grants two basic actions: Haste (bonus, 2 Mana: an ally within 6 m gets one extra primary action and +3 m of movement for 4 turns; an Enchanter, itself included, can't be Hasted, so stacked Enchanters can't keep each other Hasted) and Mind Spike (primary cantrip, 1-4 + Wits Psychic, 2-8 from level 5, 3-12 from 11; the command's `Discards`, up to 2 cards from hand, add steps of 1-4 equal to each card's Mana cost plus its rarity bonus: Uncommon +2, Rare +4, Legendary +6) |
| WardingPrayer | Grants the Answered Prayer reaction |
| RighteousSmite | Once per turn, the first melee hit can spend Faith (the command's `Empower`): 1-8 Holy per point, up to 2 (3 from level 5, 4 from level 11), doubled on a crit, no modifier. The most hurt ally within 4.5 m (you included) heals half the Holy damage rolled (at least 1) |

`FSimCommand::Empower` is ignored by anything but those two paths. The AI empowers with all it can spare:
an Evoker with all its Mana, a Zealot with all its Faith less the cost of its cheapest other Faith card.

The numbers above are placeholders for the tuning pass.

## Monsters

Monster templates in `units.json` take the same resource fields as classes (`resource`, `resourceMax`,
`resourceStart`, `resourcePerTurn`, `resourceOnMeleeHit`, `resourceOnDamaged`). Agile monsters (goblin,
cutthroat, archer) use Energy (3, starts full, +2 a turn); heavy hitters (brute, ogre, captain) use Fury
(cap 6, +2 on landing melee damage, +1 when hurt). Decks are 8 to 10 cards: role cards from the class
pools plus `"pool": "monster"` cards.

| Monster | Tier | Plays like | Signature cards |
| --- | --- | --- | --- |
| Goblin Skirmisher | Minion | hit and run | rusty_blade, pack_tactics, skitter |
| Bandit Cutthroat | Standard | flanks the softest target | cheap_shot, backstab, garrote |
| Bandit Archer | Standard | holds range | crippling_shot, aimed_shot, volley, overwatch |
| Orc Brute | Standard | heavy hits | brutal_swing, headbutt, execute |
| Ogre | Elite | big swings, knockback | smash, ground_slam, boulder_toss |
| Bandit Captain | Boss | buffs allies, two turns a round | rally, commanding_strike, rallying_cry |

Bosses act twice a round: a second entry in the turn order at initiative - 10.

## Enemy intents

At the start of each round every enemy commits an intent: the card (or basic attack) it means to use
as its primary action, and the target. Candidates are the basic attack and every primary card in hand
aimed at an enemy or itself (no movement cards), against every enemy within movement + reach; the best
estimated value wins, bloodied targets count 25% more, and a Taunted enemy plans on its taunter. With
nobody in reach it plans a basic attack on the nearest hero and walks toward it. Planning uses no RNG.

Hero AI card habits (`SimController`, `SimCards::EstimateValue`): a shooter or caster next to an enemy plays
a movement card that gets it clear before it shoots (worth `CardEscapeValue`, half if the move provokes); a
push is worth more when it shoves an enemy off a shooter or caster; resource gains are worth 0.8 a point
that fits under the cap; and a melee fighter out of reach walks in and swings instead of throwing
something (Hurl Axe, Throwing Knife) when the swing from there is worth at least as much.

On its turn the AI plays the intent if it can, walking into range first if needed; otherwise it
retargets the same card; otherwise it falls back to its usual choices. Outcomes (IntentResolved):
Kept, Retargeted (same card, other target), Fallback (the primary went to something else), Abandoned
(no primary action, or the unit went down or was stunned first). A boss's second turn plans again.
Intents are secret for now: the greybox shows them only in a debug overlay (I).
