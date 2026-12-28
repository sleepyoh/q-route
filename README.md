<div align="center">

<img src="qroute.svg" width="96" alt="">

# Grim Dawn Q-Route

**Know where to go in Grim Dawn, without alt-tabbing to a wiki.**

Quest arrows, real walking distances, farm routes and achievement hunting, drawn right on the game's own minimap and maps.

![Game: Grim Dawn x64](https://img.shields.io/badge/game-Grim%20Dawn%20x64-8b1e1e)
![Platform: Linux, Steam Proton](https://img.shields.io/badge/platform-Linux%20%C2%B7%20Steam%20Proton-1b2838)
![Read-only: never touches saves](https://img.shields.io/badge/saves-never%20touched-2e7d32)
![License: GPL-3.0-only](https://img.shields.io/badge/license-GPL--3.0--only-blue)

[Install](#install) · [Controls](#controls) · [Farm routes](#farm-routes) · [Achievements](#achievement-mode) · [Is it safe?](#is-it-safe)

<img src="docs/hero.jpg" alt="Q-Route in the Lost Oasis: the quest, who to find, and 244 m to the Tomb Entrance, next to the minimap">

</div>

The quest log says *"Defeat Morgoneth at the Tomb of the Heretic"*. Q-Route says **244 m to Tomb Entrance**, and points at it.

| Every tracked quest | Where you have been | Through the right door |
|:---:|:---:|:---:|
| <img src="docs/quests.jpg" alt="Gold and teal arrows on the rim of the minimap"> | <img src="docs/trail.jpg" alt="A thin yellow line on the minimap"> | <img src="docs/doors.jpg" alt="2383 m to Cave Entrance"> |
| Gold is the one you follow, teal are the others | A thin yellow line shows where you walked | Target in another area? It leads to the way in |

## Why it is more than an arrow

- **Real walking distances.** The nearest target, door and riftgate are picked by the actual walk, from the game's own walkable-ground data.
- **It knows the hidden steps.** Some quests need things the log leaves out: an item to fetch, an altar, a wall to blow up.
  For about 100 of those objectives it leads you through the steps in order, and sees what you carry to know how far you are.
- **Work first, talk last.** It sends you back to the quest giver only when everything else in that step is done.
- **Quests inside quests.** If a quest waits for other quests, it leads to what those need.
- **Openings that move.** Some caves and red rifts open at one of several spots each time you load in. It leads to the nearest, then on to the next if that one is shut.
- **Up to date with your game.** Quest and map data is read from your own installation, not from a list that goes stale.

## Three modes, one key

**Shift+F9** steps through them.

| Mode | What it leads to |
|---|---|
| **Quests** | Your tracked quests, nearest first |
| **Farming** | A route you walked and recorded earlier, as a blue line on the map and minimap |
| **Achievements** | Selected achievements you do not have yet. Each one drops off the list once Steam has it |

On the maps, a gold star marks where to go next and a gold arrow sits over the best riftgate you have unlocked.

## Install

You need Linux, Grim Dawn on Steam (Proton), Python 3, the `lz4` library and `podman`, which compiles the mod in a container.
Get `g++` or `clang++` too: without one, distances are straight lines instead of real walks. The route app also needs PySide6.

Close the game, then:

```sh
git clone https://github.com/sleepyoh/q-route.git
cd q-route
./install.sh
```

Start the game as usual. **No Steam launch options are needed.** The first build downloads the compiler container, so give it a moment.

- **Game not found?** Pass its folder: `./install.sh "/path/to/Grim Dawn"`
- **After a game update,** or Steam's "verify files": run `./install.sh` again.
- **To remove it:** `./uninstall.sh` puts the game's own file back.

**Windows and Steam Deck:** not tested on either. The install scripts are for Linux only.

## Controls

| Key | Action |
|---|---|
| **F9** | Show or hide everything |
| **Shift+F9** | Next mode: quests, farming, achievements |
| **F10** / **Shift+F10** | Next / previous objective, or farm route in farm mode |
| **Alt+F10** | Lock the current objective or route, or unlock it |
| **Alt+F9** | In achievement mode: swap between the normal and the Ascendant achievements |

Only quests that are *tracked* in the quest log are followed.

## Farm routes

Walk your favourite farming run once, and Q-Route leads you through it every time after that.

<p align="center"><img src="docs/app.png" width="760" alt="The route app with two routes and a drawing of the chosen one"></p>

Start the app with `./qroute-app`, best on a second monitor. `./menu.sh` adds it to your app menu.

1. Press **Record** and walk the route in the game. Start at the riftgate where the farming begins.
2. Stop, cut off the ends you do not want, and give it a name.
3. **Use in game**. A blue line shows the way, on the local map and the minimap.

Had a great run but **forgot to record?** That button takes everything you walked since you loaded in.

**Farm runs:** tick two or more routes to do them one after another. The text by the minimap shows what is next and which riftgate it
starts at. When you are done with a route, take that gate and the next one is picked for you. Finished routes get a green tick on the
riftgate map until you load in again. Going home to sell changes nothing: step back through your personal riftgate and the route goes on.

The app is only for making and choosing routes; following them works without it. Routes are small text files in `routes/`, easy to share.
Two are included to try.

## Achievement mode

29 marks: 17 for normal achievements and 12 for Ascendant ones, with one-shot chests, lore notes, hidden caches and bosses among them.
Ascendant ones are named in red, with a warning while Ascendant mode is off.

It does not cover every achievement in the game. [ACHIEVEMENTS.md](ACHIEVEMENTS.md) lists the ones it does, and gives tips for some without a fixed place.

## Is it safe?

- **It only looks and draws.** It reads the game's state and draws on the HUD. It never changes your character, items, quests or saves.
- **No network code.** The mod, the app and the tools do not connect to anything. Only the build downloads a compiler container.
- **You build it yourself** from the source here. There is no ready-made DLL to trust.
- **It gives up politely.** If a game update changes something it relies on, it turns itself off and says so in the log.

It does load into the game: the game's `libogg.dll` is replaced by one that passes every call on to the original.
It has only been played in single player, so please leave it out of multiplayer.

## Settings

Edit `qroute.ini` in the game's `x64` folder, then restart the game.

| Setting | Default | Meaning |
|---|---|---|
| `arrow` | `0` | Big arrow around your character |
| `text` | `1` | Quest text beside the minimap |
| `minimap` | `1` | Minimap marks |
| `map` | `1` | Map window marks |
| `trail` | `1` | Yellow line on the local map where you walked |
| `trail_minimap` | `1` | The same, fainter, on the minimap |
| `toggle_fkey` | `9` | Show/hide key (9 = F9, 0 = none) |
| `next_fkey` | `10` | Next objective key (10 = F10, 0 = none) |

## Limits

- Arrows point straight at the target or the next door, not along the path. Distances do follow the walkable ground.
- Gates that take a Skeleton Key are not marked, since the game does not record that they are open. The text says to bring a key.
- Other locked gates are only known where a quest step has been written down for them in `tools/chains.json`.
- Crafting materials, monsters found nearly everywhere and some scripted objectives have no fixed place, so they get no mark.
- Main campaign and expansions only. Not the Crucible, Shattered Realm or other mods.

## Something wrong?

Look at `qroute.log` in the game's `x64` folder, and include it if you open an issue. Each launch starts a new one; the five before it
are kept as `qroute.1.log` (the newest) to `qroute.5.log`. `=?` after a quest step means no place is known for it.

<details>
<summary><b>How it works, and what each file does</b></summary>

The installer reads quests, doors and maps from your game into an index. The game's `libogg.dll` is replaced by one that forwards every
call to the original, kept as `libogg_real.dll`. That loads Q-Route with the game, where it hooks a few functions to read quest progress and draw.

| File | Role |
|---|---|
| `src/qroute.cpp` | Hooks the game and draws |
| `src/nav.h` | Picks targets and plans the way |
| `src/trail.h` | Remembers where you walked |
| `src/farm.h` | Farm routes: how far along you are and what comes next |
| `src/link.h` | The files shared with the app |
| `app/`, `qroute-app` | The route app |
| `tools/build_index.py` | Reads quests, doors and maps from your installed game into the index |
| `tools/chains.json` | Hidden steps of quests, written by hand and checked against your game when the index is built |
| `tools/walkmap.cpp` | Turns the game's navigation data into a compact walking map |
| `routes/` | Farm routes |
| `tests/` | Tests, all without the game or a window |

Build without installing: `./build.sh`. Run all tests after an install: `tests/run.sh` (needs `g++`).

</details>

## About this project

I made this for my own game, with Claude (an AI agent) writing most of the code, and tested it by playing: hardcore, on Ultimate.
I'm sharing it because it might save you some time too, but I can't promise support. Found a quest it gets wrong? Issues and forks are welcome.

## Credits and license

GPL-3.0-only, see [LICENSE](LICENSE). Quest reading and compass detection are based on GDCompanion,
Copyright (C) 2026 BunniBranch and contributors. [MinHook](src/minhook) is BSD-licensed.

Unofficial fan project, not affiliated with Crate Entertainment. Grim Dawn and the game art in the screenshots belong to them.
