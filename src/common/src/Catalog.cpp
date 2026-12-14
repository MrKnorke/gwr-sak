#include <gwr/Catalog.h>

#include <gwr/I18n.h>
#include <gwr/Json.h>
#include <gwr/TextUtil.h>

#include <algorithm>
#include <format>
#include <system_error>

namespace gwr {

std::string_view CategoryName(Category c)
{
    switch (c) {
    case Category::Widget: return "Widget";
    case Category::Window: return "Window";
    case Category::Tool: return "Tool";
    case Category::Plugin: return "Plugin";
    }
    return "?";
}

Category ParseCategory(std::string_view s)
{
    const auto lower = text::ToLowerAscii(s);
    if (lower == "widget") return Category::Widget;
    if (lower == "window") return Category::Window;
    if (lower == "tool") return Category::Tool;
    return Category::Plugin;
}

const std::vector<ModuleInfo>& BuiltinModules()
{
    static const std::vector<ModuleInfo> modules = [] {
        std::vector<ModuleInfo> m;
        auto add = [&m](std::string id, std::string name, std::string description, std::string icon, Category category,
                        std::vector<std::string> tags, bool default_enabled, bool gameplay = false) {
            ModuleInfo info;
            info.id = std::move(id);
            info.name = std::move(name);
            info.description = std::move(description);
            info.icon = std::move(icon);
            info.category = category;
            info.tags = std::move(tags);
            info.default_enabled = default_enabled;
            info.gameplay = gameplay;
            m.push_back(std::move(info));
        };
        add("clock", "Clock", "Shows the local time on screen. 12/24 hour format, optional seconds.", "clock",
            Category::Widget, {"time", "uhr", "hud"}, true);
        add("instance_timer", "Instance Timer",
            "Time since you entered the current map or mission, the classic run timer.", "timer", Category::Widget,
            {"timer", "speedrun", "run", "mission", "hud"}, true);
        add("objective_timer", "Objective Timer",
            "Split times per mission objective for DoA, FoW, UW, Deep, Urgoz and dungeons, with history of past runs. Click an objective to post its times to party chat.",
            "timer", Category::Window, {"splits", "speedrun", "doa", "fow", "uw", "dungeon", "toolbox"}, false);
        add("target_health", "Target", "Your current target: health in percent, plus absolute HP when known, with its name and level, its conditions, hexes and enchantments. Items and objects by name. Optional wiki window for the target: details, skills, drops, armor and notes.",
            "heart", Category::Widget, {"hp", "target", "health", "leben", "hud", "wiki", "npc", "boss", "drops", "toolbox"}, true);
        add("stopwatch", "Countdown & Stopwatch",
            "Manual countdown for buffs and events, or a stopwatch. Presets from 30s to 30m, beep every 30 seconds and at zero. Same as the GWR Hub timer.",
            "stopwatch", Category::Window, {"timer", "countdown", "buff", "event", "hub"}, true);
        add("notes", "Notes", "Your own notes for builds, routes and trade prices. Saved automatically while you type.", "notes",
            Category::Window, {"text", "notizen", "builds", "hub"}, true);
        add("info", "Info", "Map, district, position and target IDs. Handy for builds, guides and bug reports.", "info",
            Category::Tool, {"debug", "map", "position", "id"}, false);
        add("skillbar", "Skillbar", "Recharge timers on your skill bar and colors for how long each skill's effect still lasts, plus an optional effect monitor per skill.",
            "skillbar", Category::Widget, {"recharge", "cooldown", "effects", "toolbox"}, false);
        add("effect_durations", "Effect Durations", "Remaining time written onto the effect icons in the top right, timers for your spirits, and the vanquish counter on the Hard Mode icon.",
            "effects", Category::Widget, {"buffs", "effects", "vanquish", "spirits", "toolbox"}, false);
        add("bonds", "Bonds", "Your maintained enchantments and refrains per party member next to the party window. Click to cast, click again to drop.",
            "bond", Category::Widget, {"monk", "ritualist", "paragon", "enchantment", "refrain", "toolbox"}, false, true);
        add("travel", "Travel", "Travel to any unlocked outpost by search, district choice, favourites, retry when the district is full and the /tp chat command.",
            "globe", Category::Window, {"map", "outpost", "district", "tp", "toolbox"}, false);
        add("pcons", "Pcons", "Keeps the selected consumables (cons, candies, alcohol, lunars, speed boosts) up by using the next one when the effect ends.",
            "potion", Category::Window, {"consumables", "cons", "candy", "toolbox"}, false, true);
        add("builds", "Builds", "Team builds of skill templates: post them in party chat, load them, with optional pcons per build.", "list",
            Category::Window, {"template", "skills", "team", "toolbox"}, false);
        add("build_library", "Build Library", "Browse and manage the skill templates of the game's template folder: folders, search by name or skill, filter by primary and secondary profession, PvE/PvP/Hero, favorite/meta/testing.", "folder",
            Category::Window, {"template", "skills", "builds", "folder", "meta", "favorite", "vorlagen"}, false);
        add("hero_builds", "Hero Builds", "Hero teams: adds the heroes, loads their templates and sets their behaviour with one click.", "users",
            Category::Window, {"heroes", "template", "team", "toolbox"}, false);
        add("hero_board", "HeroBoard", "All your heroes one under the other: health, energy, status and skills, as much as the window has room for (one line per hero, the game's layout with status on the side, or status sorted into conditions/hexes and buffs). Set the behavior of all heroes at once.",
            "users", Category::Window, {"heroes", "party", "health", "energy", "status", "behavior", "passive", "helden"}, false, true);
        add("hotkeys", "Hotkeys", "Your own key or mouse button shortcuts: chat, use item, drop buff, target, move, dialog, show modules, pcons, builds, flag heroes, equip items, game keys, pet commands, in groups.",
            "keyboard", Category::Window, {"keys", "macro", "shortcut", "toolbox"}, false, true);
        add("action_bar", "Action Bar", "As many small bars as you like with 1-8 slots each: minis, pcons, summoning items, any usable item, equipment and shortcuts from your Hotkeys. Click to use, right-click to change.",
            "grid", Category::Widget, {"actionbar", "aktionsleiste", "mini", "pcons", "summon", "equipment", "shortcut", "kurzbefehl", "hotkeys"}, false, true);
        add("alcohol", "Alcohol", "Time left on your current alcohol level (lunars and salads filtered out).", "beer", Category::Widget, {"drunkard", "title", "toolbox"}, false);
        add("latency", "Latency", "Current and average ping; /ping posts it in party chat.", "signal", Category::Widget, {"ping", "lag", "toolbox"}, false);
        add("distance", "Distance", "Distance to your target in percent of the compass range and in game units, colored by range band (adjacent, nearby, area, earshot, cast, spirit).", "ruler", Category::Widget, {"range", "target", "earshot", "toolbox"}, false);
        add("server_info", "Server Info", "IP address of the game server you are on and where it is located.", "server", Category::Widget, {"ip", "server", "location", "region", "toolbox"}, false);
        add("skill_monitor", "Skill Monitor", "The last skills each party member used next to the party window, framed by outcome (completed, casting, cancelled, interrupted), plus a cast bar for long casts.", "history", Category::Widget, {"skills", "party", "interrupt", "cast", "toolbox"}, false);
        add("vanquish", "Vanquish", "Foes killed and total while vanquishing in Hard Mode.", "skull", Category::Widget, {"hm", "foes", "toolbox"}, false);
        add("damage", "Damage", "Damage, DPS, healing and condition/hex removals per party member (incl. pets, spirits, minions) as bars next to the party window, plus /dmg ranking.", "chart", Category::Widget, {"dps", "party", "healing", "pets", "toolbox"}, false);
        add("daily_quests", "Daily Quests", "Zaishen Mission/Bounty/Combat/Vanquish, Wanted, Vanguard, Nicholas and weekly bonuses for the next days. /zm /zb /zc /zv /nicholas /weekly.", "calendar", Category::Window, {"zaishen", "nicholas", "bonus", "toolbox"}, false);
        add("chat_commands", "Chat Commands", "Extra slash commands: /chest /deposit /withdraw /dialog /target /dropbuff /hm /nm /tick /ff /enter /leave /load /scwiki /resize /fps /show /hide /gwr. /gwrhelp lists them.", "chat", Category::Tool, {"commands", "slash", "chat", "toolbox"}, true);
        add("minimap", "Minimap", "Radar in place of the game's compass (which it hides): walkable area, agents by type, range circles, pings and drawings of your party (click to ping, drag to draw), quest marker and hero flags, area effect circles, your own markers and lines, the walkable path to the active quest marker, camera rotation, mouse wheel zoom and click to target.", "radar", Category::Widget, {"map", "compass", "radar", "quest", "pathfinding", "ping", "drawing", "marker", "aoe", "toolbox"}, false);
        add("mission_map", "Mission Map", "Agents, compass range, walkable terrain, your own route lines and the walkable path to the active quest marker on the game's mission map (U); click an agent to target it, right-click to lay out a route.", "compass", Category::Widget, {"map", "agents", "terrain", "route", "quest", "pathfinding", "toolbox"}, false);
        add("world_map", "World Map", "World map (M) with all outposts and areas revealed, quest markers, elite skill capture bosses as skill icons, travel portals, your Mission Map routes, outpost names, locked areas, your position, Ctrl+click to travel.", "globe", Category::Widget, {"map", "outposts", "quests", "elite", "capture", "travel", "portals", "routes", "toolbox"}, false);
        add("market", "Market", "Items and buy/sell orders listed on gwmarket.net, live, with favourites.", "cart", Category::Window, {"gwmarket", "prices", "orders", "toolbox"}, false);
        add("inventory_manager", "Inventory Manager", "All bags or all storage panes in one grid (/inventory) with merchant and trader value, salvage materials and wiki links to the collectors that take each item. Ctrl+click moves items between bags and Xunlai storage, salvage one item and keep clicking to salvage more (right-click stops), Ctrl+click a salvage kit salvages everything you tick, /sort orders your bags or storage.", "backpack", Category::Window, {"items", "salvage", "storage", "sort", "xunlai", "bags", "value", "collector", "wiki", "toolbox"}, false, true);
        add("danger_rings", "Danger Rings", "Enemy area effects (Meteor Shower, Fire Storm, Maelstrom, traps, ...) drawn as danger rings on the ground in the game world.", "alert", Category::Widget, {"aoe", "traps", "world", "overlay", "toolbox"}, false);
        add("skill_range_rings", "Skill Range Rings", "Hover a skill to see its area on the ground: AoE radius (at your target), earshot for shouts, spirit range for rituals.", "target", Category::Widget, {"aoe", "range", "earshot", "skills", "world", "overlay", "toolbox"}, false);
        add("loot_beacons", "Loot Beacons", "A pillar of light on drops chosen by rarity, Kamadan trader price or your own item name rules.", "gem", Category::Widget, {"loot", "drops", "items", "rarity", "price", "world", "overlay", "toolbox"}, false);
        add("easy_quest", "easyQuest", "Your quests as one route, like a navigation system: the best order through every quest's next waypoint and the quest givers (all first in towns, on the way elsewhere), planned again on each quest update and map change. In missions it points the way to whichever objective or bonus is nearest: spots from your best recorded run, the mission marker, NPCs with a task, else the nearest foe. The window sorts your quest log by campaign and region (main quest orange, the rest green) and holds the history of finished missions, vanquishes, dungeons and quests.", "compass", Category::Window, {"quest", "quests", "route", "navigation", "waypoint", "travel", "giver", "mission", "bonus", "history", "verlauf", "vanquish", "dungeons", "completed"}, false);
        add("texture_recorder", "Texture Recorder", "Finds the texture mod hash (GW.EXE_0x....dds) of anything on screen, character select included, and saves the texture as .dds to build your own texture mods.", "image", Category::Tool, {"texmod", "gmod", "texture", "dds", "hash", "toolbox"}, false);
        add("healpad", "Healpad", "Click-to-heal grid from the GWR Hub app. It lies on the party window's health bars: one row per bar (players, heroes, henchmen, allies, pets, summons), columns are skills. A click on a cell targets that party member and uses the skill. Column colors and saved configurations.", "heal", Category::Tool, {"heal", "party", "monk", "grid", "hub", "click"}, false, true);
        add("alerting", "Alerting", "Screen cues about your own character: a red border flashes when you take damage, the screen is tinted red below 66% Health and dark red below 33%, and flashes blue when your Energy drops below 50%. Colors and thresholds are configurable.", "alert", Category::Tool, {"health", "energy", "damage", "warning", "overlay", "screen"}, false);
        add("cut_skip", "cutSkip", "Skips cinematics automatically, optionally after a short delay. In a party it casts your skip vote.", "skip", Category::Tool, {"cinematic", "cutscene", "skip", "movie", "toolbox"}, false);
        add("party_window_compact", "Compact Party Window", "Saves space in the game's party window: hides its title, the normal/hard mode buttons and the kick, leave, enter and search buttons. Made for the Minimalus UI GWR extension.", "users", Category::Tool, {"party", "gruppe", "minimalus", "interface", "compact"}, true);
        add("ui_storage", "UI Storage", "Saves where the game's interface windows and GWR's windows and widgets are and how big they are, as named layouts. Load one with a click or /uistorage <name>, and pick which windows each layout restores.", "save", Category::Window, {"interface", "layout", "windows", "positions", "size", "save", "load", "toolbox"}, false);
        add("social_network", "SocialNetwork", "Your friend list laid out like a messenger: online status, character and map of each friend, with buttons to open a whisper chat, invite to your party or remove the friend. Search friends and add new ones, ignore players and manage the ignore list from the bar at the bottom, set your own status at the top and send common chat commands (/ff, /stuck, /age ...) from the speech bubble next to it.", "chat", Category::Window, {"friends", "freunde", "ignore", "whisper", "chat", "invite", "party", "status", "toolbox"}, false);
        add("hall_of_monuments", "Hall of Monuments", "Shows the Hall of Monuments dedications of a character (Devotion, Valor, Resilience, Fellowship, Honor) with the points they give, from hom.guildwars2.com. Export: copy the HoM code or open it in the HoM calculator.", "gem", Category::Window, {"hom", "monument", "devotion", "valor", "resilience", "fellowship", "honor", "minipet", "toolbox"}, false);
        add("item_collector", "Pre-Searing Collector", "Every item your character has had in pre-Searing Ascalon (bags, equipment, Xunlai storage): rarity, the best percentage of every upgrade on it (runes, inscriptions, weapon upgrades) and the best weapon damage found. Per character, with search and rarity filters.", "gem", Category::Window, {"pre-searing", "items", "collector", "loot", "rarity", "runes", "upgrades", "damage", "sammler"}, false);
        return m;
    }();
    return modules;
}

CatalogScan LoadCatalog(const std::filesystem::path& plugins_dir)
{
    CatalogScan scan;
    scan.modules = BuiltinModules();

    std::error_code ec;
    if (!std::filesystem::is_directory(plugins_dir, ec)) return scan;

    for (const auto& dir : std::filesystem::directory_iterator(plugins_dir, ec)) {
        if (!dir.is_directory()) continue;
        const auto manifest_path = dir.path() / L"plugin.json";
        if (!std::filesystem::exists(manifest_path, ec)) continue;

        PluginManifest manifest;
        std::string error;
        if (!json::ReadFile(manifest_path, manifest, &error)) {
            scan.errors.push_back(std::format("{}: {}", text::Narrow(manifest_path.wstring()), error));
            continue;
        }
        if (manifest.id.empty() || manifest.dll.empty()) {
            scan.errors.push_back(std::format("{}: \"id\" and \"dll\" are required", text::Narrow(manifest_path.wstring())));
            continue;
        }
        if (std::ranges::any_of(scan.modules, [&](const ModuleInfo& m) { return m.id == manifest.id; })) {
            scan.errors.push_back(std::format("{}: duplicate id \"{}\"", text::Narrow(manifest_path.wstring()), manifest.id));
            continue;
        }

        ModuleInfo info;
        info.id = manifest.id;
        info.name = manifest.name.empty() ? manifest.id : manifest.name;
        info.description = manifest.description;
        info.icon = manifest.icon;
        info.category = ParseCategory(manifest.category);
        info.tags = manifest.tags;
        info.author = manifest.author;
        info.version = manifest.version;
        info.builtin = false;
        info.default_enabled = manifest.default_enabled;
        info.gameplay = manifest.gameplay;
        info.dll = dir.path() / text::Widen(manifest.dll);
        scan.modules.push_back(std::move(info));
    }
    return scan;
}

bool MatchesSearch(const ModuleInfo& m, std::string_view query)
{
    const auto q = text::Trim(query);
    if (q.empty()) return true;
    if (text::ContainsIgnoreCase(m.name, q) || text::ContainsIgnoreCase(m.description, q) ||
        text::ContainsIgnoreCase(i18n::Tr(m.name), q) || text::ContainsIgnoreCase(i18n::Tr(m.description), q) ||
        text::ContainsIgnoreCase(m.id, q) || text::ContainsIgnoreCase(CategoryName(m.category), q) ||
        text::ContainsIgnoreCase(m.author, q)) {
        return true;
    }
    return std::ranges::any_of(m.tags, [&](const std::string& t) { return text::ContainsIgnoreCase(t, q); });
}

}
