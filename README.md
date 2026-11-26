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

## Running the sim harness

Commands are for PowerShell; adjust the engine path if UE 5.7 is installed elsewhere.

Inspect a scenario (loads SimData, prints the grid and every unit's derived stats):

```
& "D:\Program Files\Epic Games\UE_5.7\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "D:\Projects\Adventuring\Adventuring.uproject" -run=CombatSim -Scenario=bandit_ambush_l1 -unattended -nopause -nosplash -nullrhi -stdout
```

Play a scenario many times with the basic AI on both sides (win rate, fight length, HP left, hit and crit rates; one CSV row per fight in `Saved/SimRuns/`). Add `-Verbose` to print the full combat log of the first fight:

```
& "D:\Program Files\Epic Games\UE_5.7\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "D:\Projects\Adventuring\Adventuring.uproject" -run=CombatSim -Mode=Run -Scenario=bandit_ambush_l1 -Runs=1000 -Seed=1 -unattended -nopause -nosplash -nullrhi -stdout
```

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
