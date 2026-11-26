# SimData

Content for the headless combat sim, stored as JSON so it diffs cleanly in git.
The sim reads this folder from the project directory at runtime
(`FPaths::ProjectDir() / TEXT("SimData")`) through `FSimContentLoader`.
Field names are camelCase. Every load error names its file and entry id.

| File | Holds |
| --- | --- |
| `weapons.json` | Damage dice, tags (Light, Finesse, Heavy, TwoHanded, Versatile, Reach, Thrown, Ranged, Shield, Loading), range, piercing, shield armor bonus |
| `armor.json` | Category, Armor, Evasion adjustment, initiative and movement penalties |
| `classes.json` | Governing attribute, base HP, HP growth, resource pool (max, start, regen per turn) |
| `cards.json` | Card frames and effect primitives (see below) |
| `races.json` | Size, speed, +2 / +1 (or `flexibleBonus` for humans), trait id |
| `units.json` | Hero presets (class + race + point-buy scores before race) and monsters (tier + governing attribute, optional stat overrides), each with a `deck` of card ids |
| `scenarios.json` | ASCII map, unit placements, optional `drawInterval` (default 3) and `encounter` (Standard, Elite or Boss, for the harness targets) |

## Map legend

```
.  open            #  wall (blocks movement and sight)
c  low wall        ~  difficult terrain (2 movement)
^  high ground (elevation 1)
```

Placements use `"at": [x, y]`, where x is the column and y the row (row 0 is the top line).

## Formulas

Derived numbers (HP, Evasion, accuracy, speed, initiative, crit range) come from
`Source/AdventuringSim/Public/SimFormulas.h`. Monsters can override any of them
with `maxHP`, `armorValue`, `evasion`, `accuracy` or `speed`.

## Cards

A card is a frame plus a list of effects, applied in order:

```json
{
  "id": "shield_bash", "name": "Shield Bash", "pool": "warrior", "slot": "Primary",
  "resource": "Fury", "cost": 0, "requires": ["Shield"],
  "target": "Enemy", "range": "melee", "tags": ["Attack", "Melee"],
  "effects": [
    { "type": "Attack" },
    { "type": "Push", "distance": 1, "if": { "type": "OnHit" } },
    { "type": "ApplyStatus", "status": "Stunned", "duration": 1, "if": { "type": "NaturalAtLeast", "value": 17 } }
  ]
}
```

| Field | Values |
| --- | --- |
| `slot` | Quick, Primary, Bonus, Reaction (reaction cards also need `reaction`, see below) |
| `target` | Self, Enemy, Ally, AllyOrSelf, Tile |
| `range` | `"weapon"` (default), `"melee"`, or a number of tiles (needs line of sight) |
| `requires` | Weapon tags; any one on the main or off hand will do |
| effect `type` | Attack, Damage, Heal, Guard, ApplyStatus, RemoveStatus, Move, Push, Pull, Draw, GainResource, CreateTerrain |
| effect `who` | Target (default), Self, EnemiesNearTarget, EnemiesNearSelf, AlliesNearSelf, Arc; `radius` sizes the groups |
| `if` `type` | Always, OnHit, OnMiss, OnCrit, NaturalAtLeast (`value`), TargetHasStatus / TargetLacksStatus (`status`), TargetBloodied |
| statuses | Taunted, Marked, Hidden, Poisoned, Slowed, Rooted, Stunned, Silenced |

Attack fields: `weaponDice` ([W] multiples, default 1), `dice` (extra dice), `accuracy`, `piercing`,
`addModifier` (default true), `halfDamage`. Damage, Heal and Guard use `dice` (a dice string or a flat
number) plus the modifier only when `addModifier` is true. Move uses `distance`, `jump` and `noProvoke`;
Push and Pull use `distance`; ApplyStatus uses `status`, `duration` (the target's turns) and `magnitude`
(Poisoned damage); Draw and GainResource use `amount`; CreateTerrain uses `terrain`, `radius` and `duration` (rounds).

OnHit, OnMiss, OnCrit and NaturalAtLeast read the card's earlier Attack on the same target; effects on
Self or AlliesNearSelf read whether any of the card's attacks hit.

## Reactions

Every unit gets one reaction a round. It refreshes at the start of the round and is spent on other units' turns.
Reactions come from three places: every melee unit's opportunity attack, `reactions` lists on classes and
unit templates (always available), and Reaction-slot cards in hand (paid for and discarded when used).

| Reaction | Source | Window | Effect |
| --- | --- | --- | --- |
| OpportunityAttack | any melee weapon | an enemy leaves your reach | basic attack |
| Dodge | rogue class | you are attacked, before the roll | +2 Evasion against it |
| Parry | warrior class | you are hit in melee | reduce the damage by proficiency + governing modifier (min 1) |
| ProtectiveInstinct | Guardian path | you or an adjacent ally is hit | d20 + accuracy against the attack total; win and you take the hit at half damage, Taunt the attacker (if it wasn't aimed at you) and counter with a basic attack (no damage bonus) |
| Intercept | `intercept` card | an adjacent ally is hit | take the hit instead; the attacker is Taunted by you for 2 |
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
`resourceOnDamaged`. Warrior Fury: cap 8 + Might, starts at 0, +2 when the Warrior lands melee damage and
+1 when it takes damage (Guard counts). Rogue Energy: cap 3 + Agility, starts full, +2 a turn.

Heroes pick a `path` in `units.json`; each bends one rule:

| Path | Rule |
| --- | --- |
| RecklessImpulse | On the first turn of a fight, and for cards drawn since the last turn, a primary card can be played as a bonus action once the primary slot is used |
| ProtectiveInstinct | Grants the Protective Instinct reaction |
| ExploitOpening | Once per turn, a melee hit on an enemy with an opening deals +1[W] (opening: an ally of yours is adjacent to it, you were Hidden, or it hasn't acted yet) |
| SteadyAim | Once per turn, a ranged hit deals +1[W] if you haven't moved this turn or stand higher than the target |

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

On its turn the AI plays the intent if it can, walking into range first if needed; otherwise it
retargets the same card; otherwise it falls back to its usual choices. Outcomes (IntentResolved):
Kept, Retargeted (same card, other target), Fallback (the primary went to something else), Abandoned
(no primary action, or the unit went down or was stunned first). A boss's second turn plans again.
Intents are secret for now: the greybox shows them only in a debug overlay (I).
