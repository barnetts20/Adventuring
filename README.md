# Adventuring

A procedural, turn-based, LLM-assisted roguelike CRPG built in Unreal Engine 5.7.
Isometric tile grid, a party of 1 to 6, dice and card combat, and an AI
"silent DM" that assembles campaigns from a curated toolkit.

The full design lives in the project's design doc. This repo starts with the
headless combat prototype described there.

## Layout

| Path | What it is |
| --- | --- |
| `Source/AdventuringSim` | Plain C++ rules core. Depends only on `Core`; no UObjects in the rules path. Deterministic and seeded. |
| `Source/AdventuringHarness` | Editor-only module: the `CombatSim` commandlet for batch runs and the automation tests. |
| `Source/Adventuring` | Game module: presentation, actors and UI that observe sim events. |
| `SimData` | JSON content for the sim (cards, monsters, gear, presets). |
| `Content` | Unreal assets. Not in git; back these up separately. |

## First-time setup

1. Right-click `Adventuring.uproject` > **Generate Visual Studio project files**.
2. Open `Adventuring.sln`, build **Development Editor | Win64**.

Only code, config and `SimData` are in git. `Content/` and other binary assets
are ignored on purpose, so a fresh clone opens with an empty Content folder.

## Playing the greybox

Press **Play** in the editor. The project opens the engine's Basic level template and
`AdvCombatGameMode` (the global default game mode) builds the `bandit_ambush_l1` fight
from `SimData` at the world origin: grey tiles, colored cylinders for units, an isometric
camera and a debug HUD. No assets are needed. Any level works; the game mode adds a sun if
the level has none.

| Input | Does |
| --- | --- |
| Left click | Walk to a blue tile, attack an enemy marked red, or aim the selected card |
| 1-9 / click a card | Select a card (Self cards play at once); right click cancels |
| B / Space | Brace / end turn |
| Tab | Next party member when several act together |
| Reaction prompt | 1-9 picks an option, X passes |
| WASD, Q/E, wheel, F | Pan, rotate 90 degrees, zoom, focus the active unit |
| P | Autopilot: the AI plays the party too |
| F5 (R after a fight) | New fight with the next seed |
| H | Toggle the help panel |
| I | Debug: show each enemy's committed intent next to the turn order |

Pick another fight with URL options, e.g. from the console: `open /Engine/Maps/Templates/Template_Default?Scenario=duel_guardian_vs_brute?Seed=7`.
Scenarios: `bandit_ambush_l1` / `_l5` / `_l11`, `bandit_captain_l1` (boss), `ogre_den_l1` (elite), `duel_guardian_vs_brute`.

## Running the sim harness

Commands are for PowerShell; adjust the engine path if UE 5.7 is installed elsewhere.

Inspect a scenario (loads SimData, prints the grid and every unit's derived stats):

```
& "D:\Program Files\Epic Games\UE_5.7\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "D:\Projects\Adventuring\Adventuring.uproject" -run=CombatSim -Scenario=bandit_ambush_l1 -unattended -nopause -nosplash -nullrhi -stdout
```

Play a scenario many times with the basic AI on both sides (win rate, fight length, HP left, hit and crit rates; one CSV row per fight in `Saved/SimRuns/`). Add `-Verbose` to print the full combat log of the first fight, and `-NoIntents` to have enemies ignore their committed intents (an A/B check on the intent system; the CSV gets a `_nointents` suffix):

```
& "D:\Program Files\Epic Games\UE_5.7\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "D:\Projects\Adventuring\Adventuring.uproject" -run=CombatSim -Mode=Run -Scenario=bandit_ambush_l1 -Runs=1000 -Seed=1 -unattended -nopause -nosplash -nullrhi -stdout
```

Each run also writes `units_*.csv`: damage dealt and taken, downs and survival per unit.

Check the design doc's draft targets (rounds, win rates, HP left, damage-path spread, card turns, reaction prompts) across several scenarios; writes a Markdown report to `Saved/SimRuns/`:

```
& "D:\Program Files\Epic Games\UE_5.7\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "D:\Projects\Adventuring\Adventuring.uproject" -run=CombatSim -Mode=Report -Runs=200 -Seed=1 -unattended -nopause -nosplash -nullrhi -stdout
```

The report also covers what the prototype has to answer: damage per round per path, damage the Guardian prevents, cards against basic attacks, and Fury, Energy and hand size round by round. `-Scenarios=a,b,c` picks the scenarios (default: the ambush at levels 1, 5 and 11, the captain and the ogre). Each scenario's `encounter` field in `scenarios.json` (Standard, Elite, Boss) says which targets it counts toward.

Dice distribution check (results go to `Saved/SimRuns/`):

```
& "D:\Program Files\Epic Games\UE_5.7\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "D:\Projects\Adventuring\Adventuring.uproject" -run=CombatSim -Mode=Dice -Runs=10000 -Seed=42 -unattended -nopause -nosplash -nullrhi -stdout
```

Automation tests:

```
& "D:\Program Files\Epic Games\UE_5.7\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "D:\Projects\Adventuring\Adventuring.uproject" -ExecCmds="Automation RunTests Adventuring; Quit" -unattended -nopause -nosplash -nullrhi -stdout
```

Or in the editor: **Tools > Session Frontend > Automation**, filter on `Adventuring`.

## Conventions

- `main` stays buildable; work lands through feature branches.
- Unreal coding standard (tabs, `F`/`U`/`A`/`E` prefixes, braces on new lines).
- Sim code never touches UObjects, the world or wall-clock time. It takes commands in and emits events out, so fights replay from a seed and a command log.
