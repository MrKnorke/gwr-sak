# GWR SAK

**Swiss Army Knife for Guild Wars** – a modern collection of tools for Guild Wars (Reforged) that works like GWToolbox++ but is built from scratch: a launcher with tiles, an in-game toolbar on **Ctrl+F12**, more than 40 built-in modules, and custom plugins as DLLs. The **Healpad** from the GWR Hub app (called "Healbot" there) is built in as a tool.

## Usage

### Launcher (`GWR-SAK.exe`)

- All modules and plugins appear as **tiles**. At the top you can **search** by name, description, tag or category; the **filter chips** (All, Enabled, Widgets, Windows, Tools, Plugins) show the count.
- The **switch** on a tile loads the module into the game or unloads it. The **toolbar icon** next to it decides whether it appears in the Ctrl+F12 bar. Clicking the tile shows its details on the right.
- **GW Launcher plugins**: the small import button at the top right opens the plugin window. *Import from GW Launcher* takes everything from `Documents\GW Launcher\plugin` (texture mods `.tpf`/`.zip`, `.dll`) including `gMod.dll`; *Browse files...* adds single files. The copies are stored in `game-plugins\` in the settings folder. Each plugin appears as a tile under **Plugins** and is switched on and off there. **Play** loads enabled plugins automatically: Gw.exe starts suspended, `gMod.dll` (with `modlist.txt`) and DLL plugins are loaded, then the game resumes, just like GW Launcher.
- **Guild Wars**: every running client shows up within a second. **Start GWR SAK** loads the toolbox into that client, **Unload** removes it cleanly. With *Start automatically* this happens for every new client on its own; with *Close launcher after start* the window behaves like the old toolbox launcher.
- **Multilaunch** (in the Guild Wars card, on by default): **Play** can start several clients at once. Like GW Launcher, the single-instance check of Gw.exe is patched while the game is still suspended. Gw.dat is locked by the client that uses it, so every client running at the same time needs its own Guild Wars folder: *Add folder* adds the Gw.exe of another folder, *Copy folder* copies Gw.exe and Gw.dat of the main folder into a folder you pick (close the client of the main folder first). Play takes the first folder without a running client; each folder also has its own play button.
- **Ctrl+F12 bar**: preview of the icons in their order. Reorder them by drag & drop; click to choose what is visible when the game starts.
- **General**: hotkey of the bar (key names as in the GWR Hub, e.g. `Strg+F12`, `alt+f11`), in-game UI scale, names under the icons.
- All changes are saved immediately and **picked up live** by running clients. In turn, the launcher sees what was changed in the game.

Command line in the style of the old launcher:

```powershell
.\GWR-SAK.exe --inject            # load into all clients, errors as a message box
.\GWR-SAK.exe --inject --pid 1234 # only into this client
.\GWR-SAK.exe --quiet             # like --inject, without message boxes
```

### In game

- **Ctrl+F12** shows the bar with the icons of all enabled modules at the top of the screen (**Esc** or Ctrl+F12 again closes it).
  - **Click** an icon: show/hide a widget or open/close a window. Highlighted = visible.
  - **Right-click**: settings of that module.
  - **Gear**: settings window with the same tiles as in the launcher, plus the settings of every module.
- While the bar is open, **widgets can be moved** (outline visible). When it is closed, widgets pass every click through to the game.
- When the game UI is hidden (Ctrl+Shift+H) and during cutscenes, GWR SAK is hidden too.
- Modules that act in the game (Healpad) pause automatically in **PvP**, on loading screens and in character select.

### Language and texture mods

- The interface is available in **German and English**.
- Bundled (as permanent launcher plugins): `gMod.dll` and three texture mods: IGMM (All), Minimalus UI v2.1 and its **GWR extension** (restyles elements that Minimalus leaves unchanged, e.g. the weapon set slot).
- Texture mods can also be built into modules: the World Map swaps in a Realm of Torment map this way.
- Every module's UI text exists in both languages; new text is translated through `src/common/src/I18nGerman.inc`.

### Modules

Grouped by category. "Type" is the tile category in the launcher (Widget, Window, Tool).

#### Time and runs

| Module | Type | Contents |
|---|---|---|
| **Clock** | Window | Time of day widget (12/24 h, optional seconds), countdown & stopwatch from the GWR Hub (presets 30s–30m, ± steps, sound every 30 s and at 00:00) and alarms: warning beeps 1 min, 30 s, 15 s before, then a sound and a popup in the middle of the screen; sound, volume and popup configurable |
| **Instance Timer** | Widget | Run timer for every mission and explorable area (time since entering the map), area timers (Deep, Urgoz, DoA, dungeon traps, spirits) and times per mission objective, with special routes for DoA, FoW, UW, Deep, Urgoz, dungeons and ToPK. Optional splits window with history of previous runs (stored under `runs`), click sends the times to party chat, optional separate window for the current run and automatic /age; no LiveSplit |
| **Vanquish** | Widget | Defeated and remaining foes while vanquishing in Hard Mode |
| **Boss Counter** | Window | Counts how often each character has killed every boss (named foe with a boss glow), per map. Sorted by campaign, region and map with filters and name search; double-click pins a counter on the game screen, right-click resets it or travels to the nearest outpost. Per character, saved |
| **Drop Tracker** | Window | Log of everything that drops in explorable areas (items and gold): time, map, name, rarity, quantity. Filter by rarity, map and name, summary per item, copy as text; optional message for gold and green drops and for items reserved for other players |

#### Combat, target and skills

| Module | Type | Contents |
|---|---|---|
| **Target** | Widget | Target HP in %, absolute when known, bar, name, level, conditions, hexes and enchantments; items and objects with names. Next to the HP a "Weak: …" label shows which damage types the foe is weak against, from a wiki-crawled table embedded in the DLL (`data\enemy_armor.csv`) |
| **Exploitable Corpses** | Widget | Counts corpses in range that corpse skills (Ritualist, Necromancer) can still exploit; shown only with such a skill on the bar (optional) |
| **Enemies** | Window | Foes in the area like the enemy list of GWToolbox++: one row per kind with type, level, count and distance to the nearest, click targets it, search. Second tab: the pre-Searing enemy spawns recorded by the World Map (one mark per kind of foe, e.g. Charr, and per radar radius) |
| **Distance** | Widget | Distance to the target in % of the compass radius and in game units, color by range (adjacent, nearby, area, earshot, spellcast, spirit) |
| **Target Info** | Window | Target in the Guild Wars Wiki: infobox, skills with icons, drops, armor, notes |
| **Skillbar** | Widget | Recharge times on the skill bar, coloring by remaining effect duration, optional effect monitor per skill |
| **Effect Durations** | Widget | Remaining time on effect icons, timers for your own spirits (Bloodsong, Pain, Vampirism …), vanquish counter on the Hard Mode icon, aspect correction (Urgoz/Deep) |
| **Skill Monitor** | Widget | The latest skills of each party member next to the party window, border by outcome (finished, casting, cancelled, interrupted), cast bar for long spells |
| **Damage** | Widget | Damage, healing and condition/hex removals per party member (including pets, spirits and minions) as bars on the party window, DPS, `/dmg` ranking. Pet hits arrive without damage packets, so they are estimated from the foe's health loss |
| **Party Statistics** | Part of HeroBoard | How often each party member used which skill during the run (count and percent), shown in the HeroBoard window; Ctrl+click or `/skillstats [reset \| <member> [<skill>]]` posts it to party chat |
| **Alerting** | Tool | On-screen cues about your own character: red border when you take damage; light red tint below 66 % health, dark red below 33 %; short blue flash when energy drops below 50 %. Colors (with opacity), thresholds and duration are adjustable, test buttons in the settings |
| **Alcohol** | Widget | Remaining time of the current alcohol level (Lunars and salads are filtered out) |

#### Party and heroes

| Module | Type | Contents |
|---|---|---|
| **Healpad** | Tool | Grid from the GWR Hub, see below |
| **Bonds** | Widget | Maintained enchantments and refrains per party member next to the party window; click casts, click again removes |
| **HeroBoard** | Window | All heroes stacked: health, energy, status and skills, as much as the window has room for (one row per hero, the game's layout with status on the side, or status sorted by conditions/hexes and buffs). Set the behavior of all heroes at once, flag formations (rows or crescents), and the party statistics. In outposts each hero gets **Post build** and **Kick** buttons in place of the status icons, and a *Leave party* button sits in the top bar |
| **Compact Party Window** | Tool | Saves space in the party window: hides the title, Normal/Hard Mode buttons, and the kick, leave, enter and search buttons. Pets can sit beside their owner (half-width bars), and a **Companions window** can take pets, allies, minions and summons out of the party window into a window of their own (health in %, row height adjustable; the Healpad grid follows). Meant for the Minimalus UI GWR extension |
| **SocialNetwork** | Window | The friends list like a messenger: online status, character and map per friend, buttons for whisper, party invite and remove. Search and add friends, ignore players and manage the ignore list, set your own status, common chat commands (/ff, /stuck, /age …) via a speech bubble. Includes the **Dungeon Finder** (compass button in the header): list of dungeons and today's Zaishen Mission/Bounty/Vanquish; one click travels to the outpost where groups meet for it and posts in English in local and alliance chat that you are looking for a group (text, channels and district adjustable, optional [HM]). Likewise the **trade chat** (trade button next to it): live trade chat from Kamadan or Ascalon via kamadan.gwtoolbox.com as a view in the same window, searchable (`/trade <text>`), with optional alerts for keywords in game chat Settings tab **Chat Filter**: port of the GWToolbox Chat Filter (hides messages by kind: drops/pickups, announcements, warnings, 9 Rings, lunars, skill points, PvP/faction, targetting messages; by words or regular expressions `/pattern/flags` per channel; by player, also in trade chat; optionally messages from channels you turned off). |

#### Builds and character

| Module | Type | Contents |
|---|---|---|
| **Build Library** | Window | Tabs *Library*, *Randomize*, *Team builds* and *Hero teams*. Browses and manages the skill templates in the game's Templates folder: folders, search by name or skill, filter by primary/secondary profession, PvE/PvP/Hero, favorite/meta/testing (extra data per folder in a JSON file). Also holds **team builds** (post to party chat, load one build, pcons per build, import `[Name;Code]` from the clipboard) and **hero teams** (stored as `.gwrhero` files in the template folders: 1–7 heroes with template and behavior, Normal/Hard Mode; *Load team build* assigns one hero per build by primary profession). Teams of the old Builds / Hero Builds modules are imported once. With a random generator: rolls a build for you or a hero from your unlocked professions and known skills (max-damage weapon from your bags, attribute spread from the wiki table, elite skill in slot 1), equips the weapon and loads the template |
| **Pre-Searing Collector** | Window | Every item a character has had in pre-Searing Ascalon (bags, equipment, Xunlai storage): rarity, the best percentage of every upgrade on it (runes, inscriptions, weapon upgrades) and the best weapon damage found, parsed from the item descriptions. Per character, with search and rarity filters |
| **Hall of Monuments** | Window | Shows a character's monument dedications (Devotion, Valor, Resilience, Fellowship, Honor) with the points they give, from hom.guildwars2.com; export as HoM code or link to the HoM calculator |
| **Notes** | Window | Your own notes, saved automatically |

#### Maps and navigation

| Module | Type | Contents |
|---|---|---|
| **Hero Flags** | Widget | Flag buttons for heroes 4-7 under the game's compass (the game only has 1-3) with a red X that clears all flags; optionally removes flags automatically when you move beyond earshot or compass range from them (off by default) |
| **Minimap** | Widget | Replaces the game's compass (which is hidden): walkable area, agents by type, range circles, party pings and drawings (click pings, drag draws, both sent to the party), quest marker and hero flags, circles for enemy (optionally your own) area effects, custom markers and lines per map (Shift+click / Shift+drag), path to the active quest marker, camera rotation, mouse wheel zoom, click to target |
| **Mission Map** | Widget | Mission map (U): agents, compass radius, click to target, walkable terrain (rest dimmed, edge outlined), custom routes per map via right-click, line to the active quest marker along the shortest walkable path (pathfinding like GWToolbox) |
| **World Map** | Widget | World map (M) combining GWToolbox's World Map and Cartographer: all outposts and areas revealed; unexplored tiles of the continent (plus those only explorable via gate glitch or not at all), exploration in % per area and continent, on the current map the worthwhile standing spots with a path to the best one; walkable terrain of all missions (optionally all areas) straight from `Gw.dat`; elite skill bosses as skill icons by profession/campaign with all capturable skills and drops (wiki); green (unique) items per area and at the boss; quest givers with "!" (remembered per character); all quest objectives of the log (exact, last seen or target area) with a path to the active quest, click = active quest; a combobox switches the continent shown on the map (ship and Asura gate icons hidden); travel portals, routes from the Mission Map, place names, locked areas, your own position, Ctrl+click travels; the monthly Nightfall treasure chests (per character: last opened in the tooltip); panel on the map with layers and search (skill, boss, item, area); custom markers via Shift+click (on a location, an elite skill icon or a green ring; Shift+click on the marker removes it; also via right-click menu and clicking a search result), listed in the panel as a table with area, elite skill and items |
| **easyQuest** | Window | Tabs for Prophecies, Factions, Nightfall, Eye of the North, General, Pre-Searing, **Dailies** and **History**. The quest log is sorted by campaign and region (main quest orange, rest green) with wiki links and route maps; double-click travels to the nearest outpost. Dailies: Zaishen Mission/Bounty/Combat/Vanquish, Wanted, Vanguard, Nicholas, weekly bonuses for the coming days; `/zm /zb /zc /zv /wanted /vanguard /nicholas /weekly [tomorrow]`. History: dated list of completed missions, Hard Mode clears, vanquishes, dungeons and quests, stored in `Documents\Guild Wars` next to the Templates folder (one import on first login, afterwards only what is missing; no duplicates). In a mission the second column shows the wiki walkthrough of the map. Route: all quests as one route, like a sat nav: best order through the next waypoint of each quest (walking on the map, on foot across borders, or travelling to the outpost, "Travel" button), replanned on every quest update and map change. Quest givers (NPCs with "!") are planned in: in town all of them first, on the road those with a small detour (adjustable). The next stop becomes the active quest (path on Minimap/Mission Map); a widget shows direction, remaining time and total time. In missions it guides you from objective to objective including the bonus: the game does not know the positions of mission objectives, so easyQuest records your path and the locations of completed objectives, keeps the best run per mission (with bonus over without) and guides the next run along it. With custom markers on the World Map it guides you to those instead, always to the nearest first; only reputation buffs (Sunspear/Lightbringer bounties, Kurzick/Luxon blessings, Eye of the North blessings) are planned in then, no quests or quest givers. A marker counts as reached once you are near it (an elite marker also once the skill is learned) |
| **Travel** | Window | Search outposts, district, favorites, retry when the district is full, Zaishen buttons, Urgoz/Deep via passage scroll, nearest outpost, `/tp <name or alias> [ae/ee/de/…]`, `/tp outpost\|zm\|zb\|zv\|zc\|urgoz\|deep\|stop`, `/zm travel`; double-click on a quest in the game's quest log travels to the nearest outpost |

#### Inventory and trade

| Module | Type | Contents |
|---|---|---|
| **Inventory Manager** | Window | Inventory overview (`/inventory`): all bags, all storage panes, the material storage or everything together in one large grid with item icons from `Gw.dat`, search and total value. Per item: merchant value, Kamadan trader price (materials, runes, insignias), salvage materials, Nicholas the Traveler and the collectors from the wiki (location, what they take and give) as links. Ctrl+click moves between bags and storage (Ctrl+Shift+click: choose amount); "Keep the salvage kit in hand": salvage once with the kit, then every item you click, right-click or Esc ends it; Ctrl+click on a salvage kit salvages everything checked, `/sort [storage]` sorts. The **Slot overlay** (GWToolbox Inventory Overlay) frames chosen items in the game's own inventory window: consumables, starred items, unidentified items and chosen rarities. The **Account Inventory** tab remembers the items of all characters and the storage; search everything at once |
| **Market** | Window | Items and buy/sell offers from gwmarket.net, live, with favorites |
| **Pcons** | Window | Keeps selected consumables active (cons, sweets, alcohol, lunars, town speed boost, XP scrolls), refills from storage in outposts, selection per character |

#### World overlays

| Module | Type | Contents |
|---|---|---|
| **Danger Rings** | Widget | Enemy area effects (Meteor Shower, Fire Storm, Maelstrom, Chaos Storm, Lava Font, traps …) as pulsing warning circles on the ground of the game world; your own AoE optionally in green |
| **Skill Range Rings** | Widget | While hovering a skill, its range as a ring on the ground: AoE radius (for targeted spells at the target), earshot for shouts, spirit range for rituals |
| **Weather** | Widget | Rain, snow, ash, fog and sandstorms in the game world around your camera, by the map's climate (rolled again every few minutes) or picked by hand with `/weather`; drawn without textures |
| **Loot Beacons** | Widget | Light pillar with pulsing rings on drops, selected by rarity, Kamadan trader price (two thresholds) or custom name rules (text or `/regex/`) |

#### Convenience and controls

| Module | Type | Contents |
|---|---|---|
| **Action Bar** | Widget | As many small bars as you like with 1–8 slots each: minis, pcons, summoning items, any usable item, equipment, shortcuts from your Hotkeys or hero skills. Click uses, right-click changes |
| **Hotkeys** | Window | Custom keys/mouse buttons: chat, item, drop/use buff, target NPC, move, dialog, show module, pcons, build, flag heroes, equip gear, send game keys, pet commands, groups on/off; condition "in range of an NPC"; hotkeys can be organized in groups |
| **Chat Commands** | Tool | `/chest /deposit /withdraw /dialog /target /dropbuff /hm /nm /tick /ff /enter /leave /load /scwiki /resize /fps /show /hide /gwr`, `/gwrhelp`. Typing `/` in the chat input or in the hotkey editor suggests the five most-used matching commands (Tab or click takes one) |
| **cutSkip** | Tool | Skips cutscenes automatically (`GetIsInCinematic` → `SkipCinematic`), once per cutscene, optionally after an adjustable delay and with a notice. In a party this is your vote to skip. "Skip now" button in the settings |
| **Launcher** | Tool | Everything around the game window. **Login screen**: the game's own link list (create account, add access code, reset password, test computer, support) is hidden and replaced by an account menu in the GWR SAK style (create account, add access code, reset password, plus manage account / manage access codes / delete account, which open the ArenaNet account or support page in the browser); next to it an announcement feed like a social timeline with the seasonal events of guildwars.com (picture, dates, text, badge "now / in N days"), read from the event page in the game's language (last copy cached for offline use), a click opens the event page. **Character select**: the store message is hidden. **Game window**: the task bar button flashes or the window comes to the front (per event) on a map load, trade request, cinematic start/end, a party member pinging your name and a quest being added or updated; the window title shows the logged-in character. The login screen's link list is recognized by its shape (the lowest group of stacked thin rows); if that fails, "Write login frames to the log" in the settings lists every frame |
| **UI Storage** | Window | Saves position and size of the game windows (the window entries of the interface settings, `GetWindowPosition`/`SetWindowPosition`, like GWToolbox) and of the GWR windows and widgets as named layouts and loads them again: by click, double-click or `/uistorage <name>`; `/uistorage save <name>` saves. Per layout you choose which windows it restores; optionally also which game windows are open |

#### Info and diagnostics

| Module | Type | Contents |
|---|---|---|
| **Game Infos** | Window | Map, district, positions, IDs (click copies), dialogs, items, quests, resign log, plus the game server IP and its location (ipapi.co, fallback ipwho.is; remembered per server) |
| **Latency** | Widget | Current and average ping, `/ping` posts it to party chat |
| **Texture Recorder** | Tool | Finds the texmod hash (`GW.EXE_0x….dds`) of anything on screen, including character select, and saves the texture as `.dds` – for building your own texture mods |

GWR SAK's own modules are Healpad, HeroBoard, Build Library, SocialNetwork (with Dungeon Finder), easyQuest (with Dailies and History), Hall of Monuments, Pre-Searing Collector, Boss Counter, Drop Tracker, Action Bar, Alerting, cutSkip, Compact Party Window and Texture Recorder; the rest are ports of the GWToolbox++ features of the same name. Still missing compared to the original:

- **Skill icons**: read from `Gw.dat` like in GWToolbox (Bonds, Target Info, Party Statistics, World Map). While an icon is loading or cannot be read, a tile with an abbreviation (e.g. "PB") in the profession color is shown instead.
- **Effect Durations**: spirit timers appear as a separate row of icons below the effects instead of as effect icons in the game (this GWCA version lacks `AddCustomEffect`).
- **Build Library**: no reroll to another character, no skill locks for heroes, no import of GWToolbox build files.
- **Damage**: condition/degen damage is broken down by skill in the Ctrl+hover tooltip (plus degen DPS), but not per condition type; pet damage is an estimate.
- **Weather**: untextured particles (streaks, squares, soft fans) instead of GWToolbox's textures.
- **Party Statistics**: every activation is counted, including interrupted ones, as in GWToolbox.
- **Minimap**: own ImGui rendering instead of GWToolbox's Direct3D renderer; custom markers are circles and lines (no polygons, not on the terrain of the game world); no shadow step/Recall line, no flagging via the minimap.
- **Danger Rings, Skill Range Rings, Loot Beacons**: fixed-function D3D9 pipeline instead of GWToolbox's shaders (distance fade on the CPU); terrain fitting only via heightfield and walkable planes, without GWToolbox's index of object surfaces (railings, crates); loot rings as geometry instead of a texture from `Gw.dat`; no prices from the Pre-Searing table.
- **Mission Map**: terrain and routes via ImGui instead of Direct3D; no minimap layers (pings, effects), no custom quest markers. Pathfinding to the quest marker does not know teleporters and travel portals within an area or paths into other areas; it routes around closed gates.
- **World Map**: "already captured" is only detected for your own professions; an area's portals only appear after you have entered it once with GWR SAK; no cross-area pathfinding. The game only knows explored tiles for the continent you are currently on; which tiles are explorable at all comes from the data baked with GWToolbox's Cartographer (`CartographyData.h`). The game only reports quest givers for NPCs near you: a quest giver appears once the character has been in the area, and disappears when the character sees it without "!" – there is no list of all quests with prerequisites. Quest objectives in other areas are exact if you have been there with the quest already, otherwise the star sits on the target area. The greens come from the wiki lists "unique items by drop location" (`scripts/make-green-items.py`); every boss that drops one gets a green ring at its spot: exact if it is in the elite boss list or has been seen once with GWR SAK, otherwise approximate from the area map in the wiki (`<Area>/Map`, `scripts/data/green-items/boss_spots.tsv`), aligned to elite bosses and outposts. Chests and regular foes remain a counter on the area. Mission paths are the walkable terrain of the map, not a planned route.
- **Market**: browsing only, no shop of your own.
- **Inventory Manager**: no bulk selling/identifying, no context menus in the game's inventory; item icons that are not stored as ATEX images in `Gw.dat` appear as abbreviations; storage panes from an earlier outpost visit are only remembered until reload.
- **Chat Commands**: of the roughly 50 GWToolbox commands, the most common ones are included (list with `/gwrhelp`).

### Healpad

A grid that sits automatically on top of the HP bars of the party window (the same bars the Damage meter aligns to): **one row per bar**, i.e. player, heroes, henchmen, as well as allies, pets and summons. The rows follow the party on their own; you do not need to set their count or position. **Columns = skills** (1–8, default 4). A **mouse click on a cell (bar, column)** selects the party member and, after *Delay select → skill* (20–300 ms, default 100 ms), uses the skill. While a sequence is running, further clicks are ignored (watchdog after 1.5 s). If the party window is hidden, there is no grid.

- **Eye** above the grid: show/hide the grid (or via the Ctrl+F12 bar).
- **Column colors** (red, yellow, blue, green, white), very transparent so the HP bars stay visible.
- **Saved configurations**: name + *Save*; the same name (case-insensitive) overwrites, *Load* restores, *X* twice deletes. Up to 30, names up to 32 characters.

Two ways to execute a click:

1. **Direct (recommended)**: change target and use the skill slot via the game API (like GWToolbox's Bonds widget). No key bindings needed; the column determines slot 1–8.
2. **Keys (like the app)**: first the party member's **select key** (your key for "select party member N", e.g. `F1`), then the column's **skill key** (default `1`, `2`, `3`, `4`). Key names as in the GWR Hub (`strg+3`, `einfg`, `1 (ZB)` …), sent as scan codes of a German keyboard. If the select key fails, no skill key is sent. Allies, pets and summons have no select key; only direct mode works for them.

## Technology

| | GWToolbox++ | GWR SAK |
|---|---|---|
| Language / build | C++, vcpkg, many dependencies | C++23, CMake presets, FetchContent, 3 libraries |
| UI | Dear ImGui (older) | Dear ImGui 1.93.1, own theme, vector icons, DPI-aware |
| Settings | INI | JSON with compile-time reflection (glaze 9.1) |
| Launcher | Process picker | Tile configuration, same UI library as in game |
| Plugins | C++ classes across DLL boundaries | Versioned ABI (`kAbiVersion`), only C types across the boundary |
| Tests | – | Catch2 3.16, 244 test cases (incl. wiki parser, daily rotation, terrain grid, pathfinding, Party Statistics, build library, randomizer, alarms, boss counter, enemy list, world overlays), 4 of them live network tests |
| Game API | GWCA | GWCA 4.8.10 (precompiled from GWToolbox++, source not public) |

Everything is 32-bit (x86), because `Gw.exe` is a 32-bit process. The exe and DLLs are statically linked against the C++ runtime, so no VC++ Redistributable is needed.

### Layout

```
CMakeLists.txt, CMakePresets.json   Build (presets vs2026, vs2022, ninja-x86)
cmake/                              Compiler options, dependencies (FetchContent)
third_party/gwca/                   GWCA: headers, gwca.lib, gwca.dll (MIT)
src/common/                         Catalog, profile (JSON), paths, key names, log
src/ui/                             Theme, icons, widgets, tile view (launcher + game)
src/sdk/                            Plugin interface (IModule, HostApi, ModuleBase, widget helpers)
src/launcher/                       GWR-SAK.exe: D3D11 window, processes, injection
src/core/                           gwr_core.dll: GWCA, DX9 overlay, Ctrl+F12 bar, modules
src/core/src/modules/               Built-in modules (incl. stage-1 ports from GWToolbox)
src/core/src/game/                  Game helpers: build card, randomizer, chat suggest, enemy armor, text decoding, party window, map geometry, chat queue, build loader, HTTP, WebSocket, wiki parser, trade protocols, world renderer (draws between world and HUD), terrain height, AoE detection
src/core/src/modules/healpad/       Healpad (tool)
src/core/src/modules/worldmap/      World Map (Cartography, collectors, traders, pre-Searing data)
src/core/src/modules/dungeonfinder/ Dungeon Finder (view in the SocialNetwork window)
tests/                              Unit tests (Catch2)
assets/                             Bundled texture mods, game plugins, mission history data
data/, tools/                       Enemy armor table (CSV) and its wiki crawler
scripts/data/                       Source tables for collectors, green items and quest wiki data
scripts/build.ps1                   Build, test, create dist\GWR-SAK.zip
scripts/update-gwca.ps1             Update GWCA from GWToolbox++
scripts/make-*.py                   Generate embedded data (collectors, green items, quest wiki, Minimalus extension)
```

In-game flow: the launcher loads `gwr_core.dll` via `CreateRemoteThread(LoadLibraryW)`. The DLL loads `gwca.dll` from its own folder (delay-loaded), initializes GWCA and hooks into the render callback, game thread and window procedure. On the first frame it starts ImGui on the D3D9 device, reads `profile.json` and loads the enabled modules and plugin DLLs.

### Files

- `%LOCALAPPDATA%\GWR-SAK\profile.json`: enabled modules, visibility, bar, hotkey (shared by launcher and game)
- `%LOCALAPPDATA%\GWR-SAK\modules\<id>.json`: settings per module (e.g. Healpad grid and configurations)
- `%LOCALAPPDATA%\GWR-SAK\imgui.ini`: in-game window positions
- `%LOCALAPPDATA%\GWR-SAK\logs\`: `launcher.log`, `core-<pid>.log`
- **Portable**: an empty file named `portable` next to `GWR-SAK.exe` puts everything into `settings\` next to the exe.

## Building

Requirement: Visual Studio 2026 or 2022 (or Build Tools) with "Desktop development with C++". CMake is included there. CMake downloads the dependencies itself on the first configure.

Easiest: double-click `Build.bat` in the project folder. Or in PowerShell:

```powershell
.\scripts\build.ps1
```

This configures, builds (Release), runs the tests and creates `dist\GWR-SAK\` as well as `dist\GWR-SAK.zip`. By hand:

```powershell
cmake --preset vs2026
```

```powershell
cmake --build build/vs2026 --config Release
```

```powershell
.\build\vs2026\tests\gwr_tests.exe
```

Output in `build\vs2026\bin\`: `GWR-SAK.exe`, `gwr_core.dll`, `gwca.dll`.

## Writing a plugin

A plugin is a folder under `plugins\` with a `plugin.json` and a 32-bit DLL:

```json
{ "id": "my_plugin", "name": "My Plugin", "description": "…", "icon": "star",
  "category": "widget", "tags": ["demo"], "dll": "my_plugin.dll", "gameplay": false }
```

```cpp
#include <gwr/sdk/Widget.h>

struct MySettings { int counter = 0; };

class MyPlugin final : public gwr::sdk::ModuleBase<MySettings> {
public:
    MyPlugin() : ModuleBase("my_plugin") {}
    void __cdecl Draw(bool* visible) override {
        if (!*visible) return;
        if (gwr::sdk::BeginWidget("My Plugin", ImVec2(200, 200))) ImGui::Text("%d", settings_.counter);
        gwr::sdk::EndWidget();
    }
    void __cdecl DrawSettings() override {
        if (ImGui::Button("+1")) { ++settings_.counter; RequestSave(); }
    }
};

GWR_EXPORT_PLUGIN(MyPlugin)
```

Settings are saved automatically as JSON (reflection via glaze; the struct must not be in an anonymous namespace). A plugin links `gwr_sdk` and `gwr_ui` (plus `gwca` if it uses the game API) and places the DLL and `plugin.json` in `bin\plugins\<id>\`. Plugins must be built with the same Dear ImGui version as the core; otherwise the core rejects them with a message on the tile.

Available icon names: `clock timer heart ruler stopwatch notes info puzzle heal gear search close pin power eye eye-off lock unlock grid play pause stop plus minus inject folder refresh check star bar alert user save trash`.

## Notes

- **Do not use together with GWToolbox++** in the same client: both hook into the same game functions. GWR SAK detects this and does not start.
- Guild Wars' **DirectX 9 renderer** is supported. If the client runs with OpenGL ES, GWR SAK reports it and exits.
- If Guild Wars runs as administrator, `GWR-SAK.exe` must run as administrator too.
- A game update may require a new `gwca.dll`: `.\scripts\update-gwca.ps1`, then rebuild.
- Automation is not allowed under ArenaNet's rules. Healpad and Bonds perform exactly one action per click. Pcons uses consumables on its own, just like in GWToolbox; whether you use it is up to you. Healpad, Bonds, Pcons and Hotkeys pause in PvP, on loading screens and in character select.
- **Online services**: Target Info queries `wiki.guildwars.com` (only the English name of the target), as does the World Map when hovering an elite boss (only its name; can be turned off); Trade connects to `kamadan.gwtoolbox.com`, Market to `gwmarket.net`, Hall of Monuments to `hom.guildwars2.com`, Server Info to `ipapi.co`/`ipwho.is`, and easyQuest fetches the map walkthrough from `wiki.guildwars.com` (English page of the current mission). No character or account data is sent. The protocols can be checked against the live servers with `gwr_tests.exe "[.network]"`.
- **Needs in-game checking**: several newer features are implemented and unit-tested but not yet confirmed in a running client (e.g. quest double-click travel, Companions window, HeroBoard outpost buttons and crescent formations, world map continent picker, Boss Counter, Weather, pet damage estimate). Report anything that misbehaves with the log from `%LOCALAPPDATA%\GWR-SAK\logs\`.
- **World Map – reveal** patches two places in the game code, like GWToolbox (one jump, one redirect). When the option or the module is turned off, GWR SAK restores the original code. If it cannot find those places in a new game version, the option simply has no effect.

## License and credits

GWCA and the core ideas come from [GWToolbox++](https://github.com/gwdevhub/GWToolboxpp) (MIT, © Guild Wars Dev Hub). Dear ImGui (MIT), glaze (MIT), Catch2 (BSL-1.0). The `Gw.dat` extractor and ATEX decoder (`src/core/src/game/gwdat`) come from [GuildWarsMapBrowser](https://github.com/Jonathan-Greve/GuildWarsMapBrowser) by Jonathan Bjørn Greve, via GWToolbox++.
