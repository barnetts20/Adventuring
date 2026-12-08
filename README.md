# Adventuring

A procedural, turn-based, LLM-assisted roguelike CRPG built in Unreal Engine 5.7.
Gridless isometric battlefields measured in metres, a party of 1 to 6, card combat with
rolled damage ranges (no dice), and an AI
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
from `SimData` at the world origin: a grey floor of half-metre plates (1.5 m is 200 units), cylinders colored
by subclass for heroes and by unit type for enemies, an isometric camera and a debug HUD. No assets are needed. Any
level works; the game mode adds a sun if the level has none.

**Combat is gridless** (Sam, 2026-12-01). Units stand anywhere and face any angle; a cylinder is exactly as wide as the
unit's footprint (Small 0.7 m, Medium 0.8 m, Large 1.2 m across), and the small block on it shows which way it faces
(more than 112.5 degrees off its facing is behind it: the Assassin's opening). Every distance is in metres and edge to
edge: melee reach is 1.5 m, Reach weapons 3 m, a card's range or area says its metres. Movement is a budget in metres
(Speed 9 m for most heroes); walking costs its length, difficult ground doubles it, climbing adds 2 m per metre up,
and turning on the spot costs 1.5 m. Every living unit blocks, allies included. Damage, healing and Guard are rolled
ranges (8-13), not dice; crit chances are percentages. Nothing snaps to the old 1.5 m tiles: the enemies weigh where to
stand from spots half a metre apart, extra enemies, a redeemed hero and an illusion double are set down by distance, and
the board is one even floor. There is no tile layer under a fight at all: a scenario's character map (one character
per 1.5 m) is turned into shapes when it loads, so a run of `#` is one solid block, `c` a low block that gives cover,
`~` a patch of difficult ground and `^` ground raised 1.5 m with a half-metre slope round its edge (the climb costs
movement). A card that makes terrain lays a true circle of it (a patch of hard going, or a pillar that shrinks to keep
clear of everyone) and takes it away again when it runs out. Placements in `scenarios.json` take `"pos": [x, y]` in
metres or `"at": [column, row]` of the map, and every fight starts with the lineup loosened a little: each unit up to
0.3 m off its written spot, the same way for the same seed, never into a wall or another body.

**Combat is collision based** (Sam, 2026-12-01). There is no roll to hit: a shot flies from the shooter, bent by its aim
error, and strikes the first unit on its line (an ally standing in the way takes it); a swing sweeps the weapon's arc
and lands on the first body the blade meets; a blast strikes everyone around it with a clear line. The roll only
decides crits. Evasion is a jink: as a blow comes in, its target slips its body up to 0.1 m for each point of Evasion
above 8, and the blow meets (or misses) the body where it went (an aimed bolt or spray too, for the unit it was aimed at). A Marksman can **Steady** (a basic action, before moving):
it gives up its whole move for the turn and its aim error drops to 40% for the rest of the turn. An Oracle's
**Forewarn** commits its lowest omen before a blow by or at its side: the blow is made one more time (two from level 6,
three from level 11), and the making that's best for the Oracle's side is kept (a miss beats any hit on an ally; the
hardest hit is kept on an enemy). Every trace is drawn on the board: party lines blue, enemy lines red, friendly fire yellow; a white
sphere marks where a blow struck, a brown box a shot a wall or cover stopped, grey lines are clean misses. Swings draw
as a wedge from where the blade started to where it met something, blasts as an orange ring (the inner ring is the
full-damage zone), shrapnel as thin orange lines, chain jumps as jagged lines, lobs as arcs, and a jink as a short green
line to a ghost ring where the body slipped to. Traces fade after 2.5 s;
`AdvTraces 2` keeps them on screen. Thrown knives and javelins draw like shots; a strike from above (Column of Light,
each hailstone of Ice Storm) draws as a line straight down from the sky. Hovering an enemy with the attack, or aiming an
aimed card (Fireball, Ice Spray, Chain Lightning, Meteor, Column of Light, Ice Storm; a storm also shows its area ring), shows sampled odds: the small dots are where sampled casts went, and the hover text lists
each unit's chance to be struck (allies marked) and its expected share of the damage.

The floor plates are only a picture of the ground: the rules don't snap to them.

| Input | Does |
| --- | --- |
| Left click | Walk to any point in the blue area (the cyan line previews the path, the yellow disc is where you stop), attack an enemy marked red, or aim the selected card |
| (aiming) | The white ring is the reach of your attack or card, orange rings show a card's area, red discs who it would hit. Point cards aim anywhere, not at tile centres |
| 1-9 / click a card | Select a card (Self cards play at once); right click cancels |
| Z X C V / the buttons above Brace | The class's basic actions in order: Haste, Mind Spike, Mending Word, Arcane Ward, Focus, Chaotic Bolt, Tempt Fate. Targeted ones aim like a card |
| Mind Spike, Tempt Fate | After picking the action, click hand cards (or 1-9) to mark discards: Mind Spike takes up to 2, then click its target; Tempt Fate takes any number, then press it again |
| [ and ] / the - + buttons | Evoker and Zealot: extra Mana (Overchannel) or Faith (Righteous Smite) to put into the next attack or card |
| B / Space | Brace / end turn |
| T / the Turn button | Turn to face the point you click next, any angle, for 1.5 m of movement (who is behind you matters for openings) |
| G | Fury action, 4 Fury, once a turn: Fury Strike (Berserker, +1[W] on the next attack) or Taunting Throw (Guardian: press G, then click an enemy within 4.5 m; +2 accuracy, 1-6, Taunts on a hit) |
| Tab | Next party member when several act together |
| Reaction prompt | 1-9 picks an option, X passes |
| WASD, Q/E, wheel, F | Pan, rotate 90 degrees, zoom, focus the active unit |
| M / the Play button | Control mode, in turn: command every hero; one hero while the AI plays its companions (and their reactions); the AI plays the whole party |
| Tab (one-hero mode) | Change which hero you play |
| P | Autopilot: the AI plays the party too |
| K | Deck manager (see below); the fight pauses while it is open, Esc closes it |
| F5 (R after a fight) | Next fight with the next seed. With attrition (the default) the party keeps its wounds: see below |
| H | Toggle the help panel |
| I | Debug: show each enemy's committed intent next to the turn order |

### Attrition between fights

The party carries its condition from one fight to the next, as in the campaign rules (`SimCampaign`): HP, injuries,
deaths and exhausted cards. A card a hero plays (or discards as a cost) is exhausted until the next long rest.
Each fight ends with the **recovery phase**: Clerics still standing say their after-battle prayers (green numbers over
the healed heroes), downed heroes get back up on 1 HP with an injury (or die at the injury limit), and a panel lists the
cards exhausted and every hero's HP, injuries and exhausted cards. A lost fight kills the party; R then starts over.

Fights are tuned as the balance sim fights them: campaign difficulty, enemies scaled to the party's size (3 to 6) and
the `sites.json` encounter tuning. `?Tuned=off` (or `AdvTuned 0`) plays the scenario as written.

The Wild Sorcerer and the Godtouched draft a 25-card deck from their open pool each day (`SorcererDraftSize`); it holds
until the next long rest, so exhaustion reaches them like everyone else.

| Console command | Does |
| --- | --- |
| `AdvShortRest` | Short rest: 1 to 4 exhausted cards back per hero, some HP and Mana; 2 a day |
| `AdvLongRest` | Long rest: full HP, one injury healed, every card back, a new day (Sorcerers draft a new deck) |
| `AdvParty` | The party's HP, injuries and exhausted cards |
| `AdvReset` | Forget the party: the next fight starts with fresh heroes on day 1 |
| `AdvControl all\|solo\|ai` | Control mode: you play every hero / one hero with AI companions / the AI plays all |
| `AdvAttrition 0\|1`, `AdvTuned 0\|1` | Attrition and tuning on or off from the next fight |
| `AdvTerrain wilds\|cave\|ruin\|off` | Play fights on generated ground (see below); restarts the fight |
| `AdvTraces 0\|1\|2` | Collision traces: off, fade after 2.5 s (default), or held on screen |
| `AdvTracesClear` | Wipe the traces on screen |

URL options: `?Attrition=off` starts every fight fresh, `?Control=ai` starts with the AI playing the party,
`?Terrain=cave` fights on generated ground.

### Generated battlefields (`?Terrain=`)

`?Terrain=wilds`, `cave` or `ruin` (or `AdvTerrain` in the console) swaps any fight's map for a generated one, seeded by
the fight seed; the party starts on the west side, the enemies on the east, front liners nearest the middle. The
generators (`SimTerrainGen`) write geometry straight into the sim, so the rules see exactly what you see:

- **Wilds**: rolling ground from a noise heightfield (hills block sight between people on either side and cost extra
  movement to climb), boulders, trees, brush (difficult) and broken low field walls.
- **Cave**: rock grown by a cellular automaton round a carved, winding passage, with a smooth outline of wall segments
  (45-degree corners, not steps) and a chamber at each end.
- **Ruin**: buildings at any angle, some L-shaped, with thin walls, doors and breaches, partition walls, rubble heaps
  (low: cover, not sight) and pillars.

Every map is checked to join both sides for a Large unit. The rules also take wall segments with a thickness, solid
polygons and a heightfield from anywhere else (`FSimGrid::Walls`, `Solids`, `Ground`, `Rock`); old ASCII maps still
work as before.

Pick another fight with URL options, e.g. from the console: `open /Engine/Maps/Templates/Template_Default?Scenario=duel_guardian_vs_brute?Seed=7`.
Pick the heroes with `?Party=`, front line first, by unit id or subclass name: `open /Engine/Maps/Templates/Template_Default?Scenario=bandit_captain_l5?Party=guardian,mender,assassin,sorcerer`. Without it you get the scenario's own party. The game mode's **Party** property does the same from the editor. Add `?Control=solo` to start in one-hero mode (or tick the game mode's **Solo Hero**); you play the first hero listed. Add `?Decks=roll` (or tick **Roll Decks**) to give each hero the creation roll (a quality roll plus Luck per deck slot); upgraded hand cards show their tier (UNCOMMON +1, RARE +2) in gold.

### World map (O)

O opens the world map (or `?World=7` on the URL opens it at the start, from seed 7). The map shows the zones the party
has seen and the routes it knows: roads solid, trails dashed, wild crossings dotted, hidden ways red. Zones next to
where you have been show as "?" until you go there.

- **In an area** (the panel on the right): walk to its locations, meet the people there, take on events (a party check
  with utility cards; a failure can start a fight), enter the dungeon (played as its run of fights, boss last), rest,
  and leave by the exit. The first time the party reaches a place, its best hero for the job rolls perception for each
  hidden way there (a barn's hay, the inn cellar): spotted ways go on the map and show at their place, missed ones stay
  hidden. **Search mode** walks at half pace (an hour between places) and gives each place you walk into, or stand at
  when you turn it on, one more roll with advantage.
- **Walkable zones**: an area is a place you walk around. Each zone is laid out from `SimData/buildings.json` (a
  blueprint cell is 1.5 m): roads in from the edge toward each neighbour, a lot for each place built
  from its blueprint, NPCs at the spots drawn for them (the innkeeper behind the bar), the hidden ways at their places
  and the way down at a site. Like the fights, the zone is gridless: walls are thin segments joining the wall cells'
  middles (with stubs up to each doorway), trees, rocks and furniture are solid shapes, and the party stands anywhere,
  in metres. Zones are organic. Towns, villages, cities, districts, cemeteries and ruins grow a street graph: main
  roads curve in from each way in (through a gate in the town wall) to a wobbly square, side streets branch off them at
  any angle and lanes off those (each kind's `streets` in `buildings.json`: block size, rounds of lanes, how often a
  street branches, how much they bend, the square's size, the gaps between houses and how far they stand back). Every
  building is a stiff piece turned to face its street, its front door one step from the paving across a threshold;
  the places take the frontage on the main roads and round the square, houses fill in along the streets (or down a
  lane of their own), and cities pack rows of houses wall to wall. Towns, villages, cities and districts are split into
  quarters with names and characters of their own (each kind's `quarters`): a market quarter with its own square, shops
  and workshops; a craftsmen's quarter of sheds and workshops; a rich quarter of wide streets, big lots and gardens
  (the temple, the keep, the manors); a poor quarter of tight lanes and row houses; a village's green and its farms.
  The places stand in the quarter they belong to, every quarter has a street of its own running into it, a city
  district takes mostly the quarter its name suggests (Market Ward, the Tanneries, Lantern Hill), and hovering open
  ground names its quarter. Cellars connect to the sewers under the main roads.
  The wilds instead bend their square plan onto the ground with a few long waves (each kind's `warp`), with lots that
  have room round them laid down stiff. Trees and rocks sit off the old lattice, and roads and trails are drawn as
  smooth bands. The tests write each zone as it lies on the ground to
  `Saved/ZoneLayouts/*_ground.svg`. The world screen steps aside and leaves its panel on the right: click any point of the ground to walk
  there in straight legs at any angle (a click on a wall or tree stops just beside it; a walk goes round a sinkhole the
  party knows of), click a person to walk up and talk (within 3.5 m); the hover marks the very point, or the person,
  with the place or quarter named beside it. Coming back into a zone puts the party where it stood. Walking into a place arrives
  there (people, events, perception, a wandering fight), the time goes by the metres walked and the ground underfoot
  (search mode walks at half pace), and hidden ways are rolled for once the party comes within 5 m. Inside a building its roof comes off; V takes
  every roof off. Step onto a road at the edge and the panel offers to leave by it; you arrive in the next zone on the
  road from this one. WASD, Q E and the wheel move the camera; Space stops; O closes. `?Walk=off` brings back the
  list of places. The sim tests write a picture of each zone of world 1 to `Saved/ZoneLayouts/` (SVG and text).
- **Big cities, floors and hidden entrances**: zones come in five sizes, from small (32 cells) to vast (512). Cities
  are large to vast and split into two or three districts, each its own zone, joined by gates you walk through (the
  map draws gate routes pale). Buildings can have floors above (inn rooms, a keep's lookout, tower floors) and cellars,
  crypts and vaults below; towns sit over sewers, ruins and cemeteries over catacombs, the wilds over caves. Click
  stairs or a ladder to take them. Above ground everything shows, and the building you stand in loses its roof and
  the floors over you; below ground only your own level shows. Trap doors, secret doors and sinkholes stay hidden until
  the party spots one (perception as you walk near, better in search mode), then get a purple ring; a hidden sinkhole
  drops whoever walks on it to the level below. Standing on a found hidden way or a city gate, the panel offers to go
  through: you come out at the matching way in the other zone, with no trip across the map. Every zone is laid out
  when the campaign starts (the journal logs how long; a world with a vast city takes about a second).
- **City blocks**: cities and districts pack row houses, townhouses, tenements, shops and workshops wall to wall along
  both sides of every street and lane. Bigger cities add large places: a cathedral (crypt below, bell tower above), a
  palace round a front court, a market hall, warehouses, barracks and manors. Sewers run under the main roads and the
  first side streets.
- **People**: click someone in the area panel to talk. Named NPCs (Brother Aldric, Captain Hollis) have dialogue trees;
  everyone answers to the interaction verbs (ask for news, read them, win them over, bribe, pick their pocket, rent a
  room...). Checks roll the party's best hero against a DC set by the NPC's personality and attitude. The specs are
  `SimData/npcs.json`, `interactions.json` and `dialogue.json`.
- **On the map**: click a zone to plan a trip (the route lights up in gold, with the hours), then **Set out**. The party
  marker crawls along the route; Space hurries it. Nights are camped (a long rest), and travellers, rumours and attacks
  come as the marker reaches them.
- **Fights** from the map play on the board with the carried party; when one ends, O or R goes back to the map and the
  journey or the dungeon carries on.

| Console command | Does |
| --- | --- |
| `AdvWorld` | Open the world map |
| `AdvWorldNew <seed>` | A new world; the party goes along (`AdvReset` first for fresh heroes) |
| `AdvWorldReveal` | Put every zone and route on the map (debug) |
| `AdvWorldSkip` | Skip the waiting fight as a win (debug) |
| `AdvWorldSpeed <hours per second>` | How fast the marker crawls (default 2) |
| `AdvWorldLog` | Print the world journal |

The rules data is `SimData/world.json` (map, routes, travel encounters), `SimData/areas.json` (locations, people,
events), the NPC specs (`npcs.json`, `interactions.json`, `dialogue.json`) and the zone blueprints (`buildings.json`). Zone danger (1-10) is distance from the start, plus warning signs from the story clocks, plus campaign progress (the party's level band, and +1 once the main clock is half full); two tiers per level band put a zone's fights at L1, L5, L11, L16 or L20 (`world.json`). At the start, far zones are level 5 and deadly to a level 1 party; as the party levels, near zones match its band and far ones sit a band above. An area takes its zone's level of the moment each time the party enters it, and a dungeon keeps the level it was built at. Debug: `AdvPartyLevel 11` sets the party's level, and `AdvDanger` lists each zone's danger and level.

### Deck manager (K)

Each subclass (Guardian, Berserker, Warlord, Assassin, Marksman, Trickster, Evoker, Enchanter, Mender, Zealot, Oracle) has a read-only
default deck and any number of saved decks; one of them is active and is what that hero fights with from the
next fight (**Restart fight with active decks** does it now). Left: subclass, its decks, New / Copy / Rename /
Delete / Make active / Reset to default. Middle: the 25 slots by role band, with notes for gear the preset
lacks, cards above the level gate (`plays as Uncommon`), mutated and changed slots. Right: the class's card
pool with search (name, rules text, tags, resource, subclass, `#slot`) and filters for slot (this slot, its band,
all), rarity, tag, subclass lean (this subclass's default cards, base deck, the other subclass, neutral), usable
with the preset's gear, hide cards already in the deck, owned only. Double-click a card (or **Put in its slot**)
to use it; editing the default deck first copies it into a new deck. A card only fits the slot of its number
(or the slot an owned copy mutated into); every class Common is always available, anything above Common has
to be owned. **Debug: roll a drop** adds an Uncommon-or-better copy of the selected slot's card to the
collection, the way loot will. The Sorcerer has no deck (it draws from the whole Magus pool).

Decks, the active deck per subclass and the owned cards live in the `Decks` save slot
(`Saved/SaveGames/Decks.sav`; delete it to start over). `?Decks=preset` (or untick the game mode's
**Use Saved Decks**) fights with the presets' decks instead. The rules are in `SimDeckBuild`
(`Source/AdventuringSim/Public/SimDeckBuild.h`), the save in `UAdvDeckSaveGame`, the screen in `SAdvDeckManager`.
On a Sorcerer, cards drawn this turn show **SURGE**: played now, they add that many extra steps of their damage or healing roll (a step is the card's `step` range, such as 1-8). A Warlord's **G** is Stand Fast: press it, then click an ally to take the next hit meant for it. An Oracle's Forewarn is offered before a blow is made: it says which omen it would spend and how many more times the blow will be made.
Scenarios: `bandit_ambush_l1` / `_l5` / `_l11`, `bandit_captain_l1` (boss), `ogre_den_l1` (elite), `duel_guardian_vs_brute`.

## Running the sim harness

Commands are for PowerShell; adjust the engine path if UE 5.7 is installed elsewhere.

Inspect a scenario (loads SimData, prints the grid and every unit's derived stats):

```
& "D:\Program Files\Epic Games\UE_5.7\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "D:\Projects\Adventuring\Adventuring.uproject" -run=CombatSim -Scenario=bandit_ambush_l1 -unattended -nopause -nosplash -nullrhi -stdout
```

Play a scenario many times with the basic AI on both sides (win rate, fight length, HP left, hit and crit rates; one CSV row per fight in `Saved/SimRuns/`). Add `-Verbose` to print the full combat log of the first fight (every shot, swing, blast and chain jump appears as a `~` trace line: where it went, how far, and what it struck or what blocked it), and `-NoIntents` to have enemies ignore their committed intents (an A/B check on the intent system; the CSV gets a `_nointents` suffix):

```
& "D:\Program Files\Epic Games\UE_5.7\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "D:\Projects\Adventuring\Adventuring.uproject" -run=CombatSim -Mode=Run -Scenario=bandit_ambush_l1 -Runs=1000 -Seed=1 -unattended -nopause -nosplash -nullrhi -stdout
```

Each run also writes `units_*.csv`: damage dealt and taken, downs and survival per unit.

Any batch mode takes `-Terrain=wilds|cave|ruin` to play every fight on generated ground (`-TerrainWidth=` and
`-TerrainHeight=` in metres, default 36 x 24). `-Mode=Terrain -Terrain=cave -Seed=3` prints one map as text, 0.5 m a
character (`#` blocks, `c` low wall or rubble, `~` difficult, digits the ground height in metres).

Mix mode (`-Mode=Mix`) plays every combination of the two subclasses per class, the stacked parties and the fourth-front-liner swaps. Add `-Magus=sorcerer` to put the Sorcerer in the Enchanter's place. Likewise `-Warrior=warlord`, `-Cleric=oracle` and `-Rogue=trickster` put the third subclass in the second one's place. Any batch mode takes `-RollDecks` to give heroes the creation roll before each fight (output files get `_rolled`).

Check the design doc's draft targets (rounds, win rates, HP left, damage-path spread, card turns, reaction prompts) across several scenarios; writes a Markdown report to `Saved/SimRuns/`:

```
& "D:\Program Files\Epic Games\UE_5.7\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "D:\Projects\Adventuring\Adventuring.uproject" -run=CombatSim -Mode=Report -Runs=200 -Seed=1 -unattended -nopause -nosplash -nullrhi -stdout
```

The report also covers what the prototype has to answer: reaction prompts split by reaction (and how often the AI took each), damage per round per path, damage prevented, healing, enemy turns spent under control, cards against basic attacks, and Fury, Energy, Mana, Faith and hand size round by round. `-Scenarios=a,b,c` picks the scenarios (default: the ambush at levels 1, 5 and 11, the captain at 1, 5 and 11, and the ogre). Each scenario's `encounter` field in `scenarios.json` (Standard, Elite, Boss) says which targets it counts toward.

Every scenario runs once per party. `-Parties=A,B` is the default, one hero of each class in each lineup so the classes compare straight across:

- A: guardian_warrior, mender_cleric, assassin_rogue, evoker_magus
- B: berserker_warrior, zealot_cleric, enchanter_magus, marksman_rogue

Heroes take the scenario's party spots in order. `scenario` in the list adds the party as placed in `scenarios.json`, and any lineup can be written as unit ids joined with `+`. `-Mode=Run` and `-Mode=Inspect` take one lineup with `-Party=A`.

Gauntlet mode (`-Mode=Gauntlet`) plays a run of fights with HP, injuries, deaths and exhausted cards carried between them (the flags are listed above `CombatSimRunGauntlet` in `CombatSimCommandlet.cpp`). Party size is a campaign setting: `-PartySize=N` (default: the party's own size) scales each fight's regular enemies (Standard and Minion tier) to round(count x N / 4), with Elite and Boss units fixed, and parties bigger than a scenario's hero spots get extra spots next to them. `-Out=Dir/name` writes the report under `Saved/` instead of `Saved/SimRuns/`.

Random stream check, a uniform roll's distribution (results go to `Saved/SimRuns/`):

```
& "D:\Program Files\Epic Games\UE_5.7\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "D:\Projects\Adventuring\Adventuring.uproject" -run=CombatSim -Mode=Dice -Runs=10000 -Seed=42 -unattended -nopause -nosplash -nullrhi -stdout
```

Everything at once (tests, the report and the two verbose fight logs), logged to `Saved/SimRuns` with a
`RunAll_summary.md` that lists each step, the test pass/fail counts and any failing tests with their errors:

```
Scripts\RunAll.bat                    # tests, report, fight logs
Scripts\RunAll.bat -Build             # compile AdventuringEditor first (close the editor, or Live Coding blocks it)
Scripts\RunAll.bat -Only Tests,Report # some of the steps: Tests, Report, FightAmbush, FightCaptain
```

New checks go in the `$Steps` list at the top of `Scripts/RunAll.ps1`.

Automation tests:

```
& "D:\Program Files\Epic Games\UE_5.7\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "D:\Projects\Adventuring\Adventuring.uproject" -ExecCmds="Automation RunTests Adventuring; Quit" -unattended -nopause -nosplash -nullrhi -stdout
```

Or in the editor: **Tools > Session Frontend > Automation**, filter on `Adventuring`.

## Conventions

- `main` stays buildable; work lands through feature branches.
- Unreal coding standard (tabs, `F`/`U`/`A`/`E` prefixes, braces on new lines).
- Sim code never touches UObjects, the world or wall-clock time. It takes commands in and emits events out, so fights replay from a seed and a command log.
