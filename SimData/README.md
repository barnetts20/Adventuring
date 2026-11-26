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
| `scenarios.json` | ASCII map, unit placements, optional `drawInterval` (default 3) |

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
| `slot` | Quick, Primary, Bonus, Reaction (reaction cards wait for the decision stack) |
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
