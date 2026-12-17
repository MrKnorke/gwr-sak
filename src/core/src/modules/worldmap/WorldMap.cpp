// The world map (M), with GWToolbox++'s World Map and Cartographer widgets (MIT) merged in:
//  - reveal all outposts and explored areas (the same two memory patches as GWToolbox,
//    reverted when the module is turned off),
//  - exploration ("cartography"): the squares of the continent you are on that you have not
//    uncovered yet, how much of each area you have explored, and on your current map the
//    squares worth standing in (the best one is marked and routed to),
//  - walkable ground of every mission (optionally of every area), read from Gw.dat, so a mission's
//    paths show before you have played it,
//  - elite skill capture locations as skill icons, filterable by profession and campaign;
//    hovering a boss shows every skill it uses and its drops from the wiki,
//  - unique ("green") items: per area who drops what, at the boss when its spot is known,
//  - quest givers with a quest to offer ("!"), remembered per character once you have seen them,
//  - every quest objective in your log: exact on your map, remembered from your last visit
//    elsewhere, else at the target area; the path to the active one; click to make a quest active,
//  - travel portals between areas, the route lines from the Mission Map and your own
//    markers and lines from the Minimap,
//  - outpost names, locked areas, your position, Ctrl+click a name to travel,
//  - a map picker (Tyria, Cantha, Elona, ...) that makes the game's map show another continent, so
//    any outpost there is one Ctrl+click away; the ship and Asura gate travel icons are hidden,
//  - quest markers in colours of your choice, the hard mode switch while in an outpost,
//  - a panel on the map to switch layers and search skills, bosses, items and areas,
//  - markers of your own (Shift+click: a spot, an elite boss or a green item boss), listed in a
//    table in the panel; easyQuest guides you to them, the nearest first,
//  - traders (merchants, material, rune and dye traders, ...) once seen; right-click one for what it
//    trades and the current Kamadan trader prices,
//  - collectors (general and armor collectors) as bags, from the wiki's lists and area maps, exact
//    once seen; hover one for what it collects and gives.
#include "BuiltinModules.h"
#include "CartographyLogic.h"
#include "Core.h"
#include "ModuleManager.h"
#include "CollectorCard.h"
#include "CollectorLogic.h"
#include "EnemyLogic.h"
#include "EnemySpawnsApi.h"
#include "SkillTrainerApi.h"
#include "GreenItemsData.h"
#include "MinimapCustom.h"
#include "PreSearingLogic.h"
#include "MissionRoutes.h"
#include "TraderLogic.h"
#include "WorldMapEliteData.h"
#include "WorldMarkersApi.h"
#include "game/EnemyArmor.h"
#include "game/GameText.h"
#include "game/GwDat.h"
#include "game/Http.h"
#include "game/MapFiles.h"
#include "game/MapTextureMod.h"
#include "game/MapGeometry.h"
#include "game/PartyWindow.h"
#include "game/QuestRoute.h"
#include "game/SkillIcons.h"
#include "game/WikiCache.h"
#include "game/WikiImages.h"
#include "game/WorldOverlayLogic.h"
#include "InventoryLogic.h"

#include <gwr/TextUtil.h>
#include <gwr/sdk/Widget.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Context/WorldContext.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Constants/Maps.h>
#include <GWCA/Context/MapContext.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Map.h>
#include <GWCA/GameEntities/Pathing.h>
#include <GWCA/GameEntities/Quest.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/EffectMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/PlayerMgr.h>
#include <GWCA/Managers/QuestMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>
#include <GWCA/Managers/UIMgr.h>
#include <GWCA/Utilities/MemoryPatcher.h>
#include <GWCA/Utilities/Scanner.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <ctime>
#include <atomic>
#include <chrono>
#include <climits>
#include <cmath>
#include <format>
#include <future>
#include <map>
#include <mutex>
#include <numbers>
#include <optional>
#include <set>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace worldmap_impl {

namespace mg = map_geometry;
namespace carto = cartography;
using GW::Constants::MapID;
using Clock = std::chrono::steady_clock;

constexpr const char* kProfessionShort[] = {"Any", "W", "R", "Mo", "N", "Me", "E", "A", "Rt", "P", "D"};
constexpr const char* kCampaigns[] = {"Core", "Prophecies", "Factions", "Nightfall"};
constexpr float kGwinchesPerUnit = 96.0f;
// Both sides of a portal sit at the same spot of the shared world map; allow for rounding.
constexpr float kPortalLinkDistance = 3.0f;
// The same quest giver seen again (NPCs wander a little around their spot).
constexpr float kSameNpcDistance = 800.0f;
constexpr auto kBirdsEyeView = static_cast<GW::Constants::SkillID>(3439);
constexpr ImU32 kGreen = IM_COL32(0x40, 0xD0, 0x40, 0xFF);
constexpr ImU32 kGlitchOnlyColor = IM_COL32(255, 205, 55, 70);
constexpr ImU32 kUncoverableColor = IM_COL32(150, 150, 150, 60);
constexpr ImU32 kStandColor = IM_COL32(255, 236, 170, 255);
constexpr ImU32 kTargetColor = IM_COL32(255, 190, 64, 255);
constexpr ImU32 kGiverColor = IM_COL32(70, 205, 95, 255);
constexpr ImU32 kQuestRouteColor = IM_COL32(255, 210, 60, 230);
constexpr ImU32 kMarkerColor = IM_COL32(90, 190, 255, 255);
constexpr ImU32 kMarkerNextColor = IM_COL32(255, 110, 190, 255);
constexpr ImU32 kMarkerDoneColor = IM_COL32(150, 150, 150, 170);
constexpr size_t kMaxSearchHits = 300;
constexpr auto kQuoteInterval = std::chrono::minutes(10);

ImVec4 Vec4(ImU32 c)
{
    return ImGui::ColorConvertU32ToFloat4(c);
}

ImU32 WithAlpha(ImU32 c, int alpha)
{
    return (c & 0x00FFFFFF) | (static_cast<ImU32>(std::clamp(alpha, 0, 255)) << 24);
}

float Pulse()
{
    return 0.5f + 0.5f * std::sin(static_cast<float>(ImGui::GetTime()) * 2.0f * std::numbers::pi_v<float> / 1.6f);
}

// A travel portal of an area, in world map coordinates.
struct KnownPortal {
    uint32_t prop_index = 0;
    float x = 0;
    float y = 0;
};

// What GWR SAK learnt about an area while you were in it: where its game coordinates sit on
// the world map (the world position of game point 0,0) and its travel portals.
struct KnownMap {
    uint32_t map_id = 0;
    float origin_x = 0;
    float origin_y = 0;
    std::vector<KnownPortal> portals;
};

// An NPC that had a quest to offer ("!") when the character last saw it. Game coordinates.
struct RecordedGiver {
    std::string character;
    uint32_t map_id = 0;
    uint32_t npc_id = 0;
    float x = 0;
    float y = 0;
    std::string name;
    std::string english;  // its English name: the wiki page
};

// A trader (traders::Kind) where it was last seen; the same for every character. Game coordinates.
struct RecordedTrader {
    uint32_t map_id = 0;
    uint32_t npc_id = 0;
    uint32_t kind = 0;
    float x = 0;
    float y = 0;
    std::string name;  // as the game shows it
};

// Where a quest's objective marker sat when the character was last in its area. Game coordinates.
struct RecordedObjective {
    std::string character;
    uint32_t quest_id = 0;
    uint32_t map_id = 0;
    float x = 0;
    float y = 0;
};

// Where a boss with an elite skill or a green item was first seen. Game coordinates.
struct RecordedBoss {
    std::string name;
    uint32_t map_id = 0;
    float x = 0;
    float y = 0;
};

// Where an enemy of pre-Searing was first seen (its spawn), English name, game coordinates.
struct RecordedSpawn {
    std::string name;
    uint32_t map_id = 0;
    float x = 0;
    float y = 0;
    uint32_t level = 0;
};

// A pre-Searing quest a character finished (handed in), by its English name.
struct RecordedQuestDone {
    std::string character;
    std::string quest;
};

// Where a Nightfall treasure chest was seen (account-wide), game coordinates.
struct RecordedChestSpot {
    uint32_t map_id = 0;
    float x = 0;
    float y = 0;
};

// When a character last opened the treasure of an area (unix seconds).
struct RecordedChestOpen {
    std::string character;
    uint32_t map_id = 0;
    int64_t opened = 0;
};

// The Nightfall treasures (Buried Treasure, Do Not Touch, Treasure Chest): once per character and about
// 30 days each. https://wiki.guildwars.com/wiki/Treasure
struct TreasureSite {
    MapID map;
    const char* kind;
};
constexpr TreasureSite kTreasures[] = {
    {MapID::Issnur_Isles, "Buried Treasure"},          {MapID::Mehtani_Keys, "Treasure Chest"},
    {MapID::Arkjok_Ward, "Buried Treasure"},           {MapID::Bahdok_Caverns, "Do Not Touch"},
    {MapID::Jahai_Bluffs, "Treasure Chest"},           {MapID::The_Mirror_of_Lyss, "Buried Treasure"},
    {MapID::Forum_Highlands, "Do Not Touch"},          {MapID::The_Hidden_City_of_Ahdashim, "Treasure Chest"},
    {MapID::The_Ruptured_Heart, "Buried Treasure"},    {MapID::The_Sulfurous_Wastes, "Treasure Chest"},
    {MapID::Domain_of_Pain, "Treasure Chest"},         {MapID::Nightfallen_Jahai, "Treasure Chest"},
};
constexpr int kTreasureDays = 30;

[[nodiscard]] const TreasureSite* FindTreasure(uint32_t map_id)
{
    for (const auto& t : kTreasures) {
        if (static_cast<uint32_t>(t.map) == map_id) return &t;
    }
    return nullptr;
}

[[nodiscard]] bool IsTreasureName(const std::string& english)
{
    return english == "Buried Treasure" || english == "Do Not Touch" || english == "Treasure Chest";
}

[[nodiscard]] std::string FormatLocalTime(int64_t unix_seconds)
{
    const auto t = static_cast<std::time_t>(unix_seconds);
    std::tm tm{};
    localtime_s(&tm, &t);
    char buf[40];
    std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M", &tm);
    return buf;
}

// A marker of your own, set with Shift+click: a spot, or a boss with an elite skill or green items.
struct CustomMarker {
    uint32_t id = 0;
    uint32_t map_id = 0;
    float x = 0;  // world map coordinates
    float y = 0;
    uint32_t skill_id = 0;  // elite skill of the boss, 0 for none
    std::string boss;       // English boss name, empty for a spot
    std::string items;      // green items of the boss there, comma separated
    bool reached = false;   // easyQuest got you there
};

// Per-character view options of the world map (the panel and the settings page). Everything else in
// WorldMapSettings is remembered data or an account-wide switch.
#define GWR_WORLDMAP_OPTIONS(X) \
    X(bool, show_outpost_names, true) \
    X(bool, show_explorable_names, false) \
    X(bool, highlight_locked, true) \
    X(bool, show_player, true) \
    X(bool, ctrl_click_travel, true) \
    X(bool, show_quests, true) \
    X(bool, show_elites, true) \
    X(bool, hide_captured_elites, true) \
    X(bool, only_locked_elites, false) \
    X(bool, elite_wiki_details, true) \
    X(bool, elite_skill_icons, true) \
    X(bool, elite_profession_frame, true) \
    X(bool, show_portals, true) \
    X(bool, show_routes, true) \
    X(float, route_thickness, 2.0f) \
    X(bool, show_minimap_custom, true) \
    X(uint32_t, elite_professions, 0x7FF) \
    X(uint32_t, elite_campaigns, 0xF) \
    X(uint32_t, locked_color, IM_COL32(255, 60, 60, 40)) \
    X(bool, show_panel, true) \
    X(bool, panel_open, true) \
    X(bool, show_fog, true) \
    X(bool, show_glitch_only, false) \
    X(bool, show_uncoverable, false) \
    X(bool, show_progress, true) \
    X(bool, show_stand_squares, true) \
    X(bool, show_stand_route, true) \
    X(uint32_t, fog_color, IM_COL32(80, 255, 120, 80)) \
    X(bool, show_greens, true) \
    X(bool, greens_my_professions, false) \
    X(bool, show_mission_paths, true) \
    X(bool, show_area_paths, false) \
    X(uint32_t, path_color, IM_COL32(255, 220, 120, 70)) \
    X(uint32_t, area_path_color, IM_COL32(200, 200, 255, 45)) \
    X(bool, show_quest_givers, true) \
    X(bool, show_quest_route, true) \
    X(bool, custom_quest_colors, false) \
    X(uint32_t, active_quest_color, IM_COL32(255, 210, 60, 255)) \
    X(uint32_t, other_quest_color, IM_COL32(255, 255, 255, 170)) \
    X(bool, show_pre_givers, true) \
    X(bool, show_pre_trainers, true) \
    X(bool, show_pre_unfound, false) \
    X(bool, show_pre_spawns, true) \
    X(bool, show_traders, true) \
    X(uint32_t, trader_kinds, 0x7FE) \
    X(bool, show_collectors, true) \
    X(bool, general_collectors, true) \
    X(bool, armor_collectors, true) \
    X(bool, show_chests, true) \
    X(bool, show_markers, true) \
    X(bool, markers_table, true)

struct MapOptions {
#define X(type, name, def) type name = def;
    GWR_WORLDMAP_OPTIONS(X)
#undef X
};

struct WorldMapSettings {
    // The options of the character that is logged in (what the code reads). Kept per character in char_options.
#define X(type, name, def) type name = def;
    GWR_WORLDMAP_OPTIONS(X)
#undef X
    std::map<std::string, MapOptions> char_options;

    [[nodiscard]] MapOptions Options() const
    {
        MapOptions o;
#define X(type, name, def) o.name = name;
        GWR_WORLDMAP_OPTIONS(X)
#undef X
        return o;
    }
    void SetOptions(const MapOptions& o)
    {
#define X(type, name, def) name = o.name;
        GWR_WORLDMAP_OPTIONS(X)
#undef X
    }

    bool reveal_all = true;
    bool realm_of_torment_map = true;  // redrawn Realm of Torment world map (texture mod, built in)
    bool hide_travel_icons = true;     // no ship and Asura gate icons on the game's world map
    std::vector<KnownMap> known_maps;

    // Panel on the world map.
    // Exploration.
    // Green items.
    // Walkable ground from Gw.dat.
    // Quests.
    std::vector<RecordedGiver> quest_givers;
    // Pre-Searing quest givers (all of them, from the wiki's list), a figure on the map.
    std::vector<RecordedBoss> pre_givers;           // where each was seen (English name, area; account-wide)
    std::vector<RecordedQuestDone> pre_quests_done;  // per character
    std::vector<RecordedSpawn> pre_spawns;  // enemy spawns seen in pre-Searing (account-wide)
    std::vector<RecordedObjective> quest_objectives;
    std::vector<RecordedBoss> bosses;
    // Traders.
    bool trader_prices = true;      // Kamadan trader prices in the right-click menu
    std::vector<RecordedTrader> traders;
    // Collectors.
    std::vector<RecordedBoss> collectors;  // where a collector was seen, by its English (wiki) name
    // Monthly treasure chests.
    std::vector<RecordedChestSpot> chest_spots;
    std::vector<RecordedChestOpen> chest_opens;
    // Your markers.
    uint32_t next_marker_id = 1;
    std::vector<CustomMarker> markers;
};

// Travel portal props (model file ids), as GWToolbox++ identifies them.
bool IsTravelPortal(const GW::MapProp* prop)
{
    if (!prop || !prop->model_info) return false;
    switch (gw_dat::FileHashToFileId(prop->model_info->model_file_name)) {
    case 0x4e6b2:  // Eye of the North asura gate
    case 0x3c5ac:  // Eye of the North, Nightfall
    case 0xa825:   // Prophecies, Factions
        return true;
    default: return false;
    }
}

// The maps the world map picker offers, in the game's continent numbers.
struct ContinentChoice {
    GW::Continent continent;
    const char* name;
};
constexpr ContinentChoice kContinents[] = {
    {GW::Continent::Kryta, "Tyria"},
    {GW::Continent::Cantha, "Cantha"},
    {GW::Continent::Elona, "Elona"},
    {GW::Continent::RealmOfTorment, "Realm of Torment"},
    {GW::Continent::BattleIsles, "Battle Isles"},
};

// The travel icons of the game's world map are entries of its map table (region type "dev region")
// that only carry a picture and a position (Gw.exe build of 2026-11-06):
//  - ships to the other continents' ports and Embark Beach (flag 0x10000: shown while the account has
//    another port to sail to),
//  - Asura gates to the Eye of the North (flag 0x8000000: shown like the map in mission_maps_to).
// The game's icon builder (GmMapWorld.cpp) skips a map with flag 0x20 ("not on the world map"),
// judged on mission_maps_to for 0x8000000 maps, so the gates lose that flag too.
constexpr uint32_t kShipIcons[] = {315, 316, 317, 498};
constexpr uint32_t kAsuraGateIcons[] = {756, 757, 758};
constexpr uint32_t kNotOnWorldMap = 0x20;
constexpr uint32_t kIconOfOtherMap = 0x8000000;

// One marker per portal: both sides of a connection are drawn once.
struct PortalMarker {
    ImVec2 world;
    uint32_t map_a = 0;
    uint32_t map_b = 0;  // 0 while the other side has not been recorded
};

bool IsOutpost(const GW::AreaInfo* info)
{
    switch (info->type) {
    case GW::RegionType::City:
    case GW::RegionType::Challenge:
    case GW::RegionType::CompetitiveMission:
    case GW::RegionType::CooperativeMission:
    case GW::RegionType::EliteMission:
    case GW::RegionType::MissionOutpost:
    case GW::RegionType::Outpost: return true;
    default: return false;
    }
}

bool IsMission(const GW::AreaInfo* info)
{
    switch (info->type) {
    case GW::RegionType::MissionOutpost:
    case GW::RegionType::CooperativeMission:
    case GW::RegionType::EliteMission:
    case GW::RegionType::EotnMission:
    case GW::RegionType::MissionArea: return true;
    default: return false;
    }
}

bool IsArea(const GW::AreaInfo* info)
{
    return info->type == GW::RegionType::ExplorableZone || info->type == GW::RegionType::Dungeon;
}

// Where GW puts a map's marker: its icon, else the centre of its name label.
ImVec2 MarkerPoint(const GW::AreaInfo* info)
{
    if (info->x && info->y) return ImVec2(static_cast<float>(info->x), static_cast<float>(info->y));
    if (info->icon_start_x && info->icon_start_y) {
        return ImVec2(info->icon_start_x + (info->icon_end_x - info->icon_start_x) / 2.0f, info->icon_start_y + (info->icon_end_y - info->icon_start_y) / 2.0f);
    }
    return ImVec2(info->icon_start_x_dupe + (info->icon_end_x_dupe - info->icon_start_x_dupe) / 2.0f,
                  info->icon_start_y_dupe + (info->icon_end_y_dupe - info->icon_start_y_dupe) / 2.0f);
}

// Replaces the game's "which carto areas has this character explored" lookup while revealing.
uint32_t __cdecl AllCartographyFlags(uint32_t, uint32_t, uint32_t, uint32_t)
{
    return 0xFFFFFFFF;
}

void Star(ImDrawList* d, ImVec2 c, float r, float rotation, ImU32 fill, ImU32 outline)
{
    ImVec2 pts[10];
    for (int i = 0; i < 10; ++i) {
        const float a = rotation - std::numbers::pi_v<float> / 2 + i * std::numbers::pi_v<float> / 5;
        const float rr = i % 2 ? r * 0.45f : r;
        pts[i] = ImVec2(c.x + std::cos(a) * rr, c.y + std::sin(a) * rr);
    }
    for (int i = 0; i < 10; i += 2) {
        d->AddTriangleFilled(c, pts[i], pts[(i + 1) % 10], fill);
        d->AddTriangleFilled(c, pts[i], pts[(i + 9) % 10], fill);
    }
    d->AddPolyline(pts, 10, outline, 1.5f, ImDrawFlags_Closed);
}

ImVec2 TextSize(ImFont* font, float size, const char* text)
{
    ImGui::PushFont(font, size);
    const ImVec2 s = ImGui::CalcTextSize(text);
    ImGui::PopFont();
    return s;
}

void OutlinedText(ImDrawList* d, ImFont* font, float size, ImVec2 pos, ImU32 col, const char* text)
{
    d->AddText(font, size, ImVec2(pos.x + 1, pos.y + 1), IM_COL32(0, 0, 0, 220), text);
    d->AddText(font, size, pos, col, text);
}

bool Near(ImVec2 mouse, ImVec2 p, float r)
{
    const float dx = mouse.x - p.x, dy = mouse.y - p.y;
    return dx * dx + dy * dy <= r * r;
}

// --- Static lookups into the green item and elite boss tables -----------------------------------

struct GreenIndex {
    std::unordered_map<uint32_t, std::vector<uint16_t>> drops_by_map;          // map id -> drops
    std::map<std::string_view, std::vector<uint16_t>> drops_by_boss;           // boss name -> drops
    std::map<std::pair<uint32_t, std::string_view>, const world_map_data::EliteBossLocation*> elite_by_boss;  // (map, name)
    std::set<std::string_view> interesting_bosses;                             // worth remembering where seen
    // Spots on the wiki's "<area>/Map" pictures, and the elite bosses on them whose world map spot is known.
    std::map<std::pair<uint32_t, std::string_view>, const world_map_data::WikiSpot*> wiki_by_boss;  // (map, name)
    std::unordered_map<uint32_t, std::vector<carto::ImageAnchor>> wiki_elite_anchors;              // map id -> anchors
};

const GreenIndex& Greens()
{
    static const GreenIndex index = [] {
        GreenIndex g;
        using namespace world_map_data;
        for (uint16_t i = 0; i < std::size(kGreenDrops); ++i) {
            const auto& drop = kGreenDrops[i];
            for (uint16_t m = 0; m < drop.map_count; ++m) {
                auto& list = g.drops_by_map[static_cast<uint32_t>(kGreenDropMaps[drop.map_first + m])];
                if (list.empty() || list.back() != i) list.push_back(i);
            }
            if (drop.regular_foes) continue;
            for (uint16_t b = 0; b < drop.boss_count; ++b) {
                const std::string_view name = kGreenBosses[kGreenDropBosses[drop.boss_first + b]];
                g.drops_by_boss[name].push_back(i);
                g.interesting_bosses.insert(name);
            }
        }
        for (const auto& boss : elite_boss_locations) {
            g.elite_by_boss.try_emplace({static_cast<uint32_t>(boss.map_id), std::string_view(boss.boss_name)}, &boss);
            g.interesting_bosses.insert(boss.boss_name);
        }
        for (const auto& spot : kWikiSpots) {
            const auto map_id = static_cast<uint32_t>(spot.map);
            g.wiki_by_boss.try_emplace({map_id, std::string_view(spot.name)}, &spot);
            const auto it = g.elite_by_boss.find({map_id, std::string_view(spot.name)});
            if (it == g.elite_by_boss.end() || it->second->coords.empty()) continue;
            const auto& c = it->second->coords.front();
            g.wiki_elite_anchors[map_id].push_back({spot.x, spot.y, c.x, c.y});
        }
        return g;
    }();
    return index;
}

bool DropInMap(const world_map_data::GreenDrop& drop, uint32_t map_id)
{
    for (uint16_t m = 0; m < drop.map_count; ++m) {
        if (static_cast<uint32_t>(world_map_data::kGreenDropMaps[drop.map_first + m]) == map_id) return true;
    }
    return false;
}

std::string DropBosses(const world_map_data::GreenDrop& drop)
{
    std::string out;
    for (uint16_t b = 0; b < drop.boss_count; ++b) {
        if (b) out += ", ";
        out += world_map_data::kGreenBosses[world_map_data::kGreenDropBosses[drop.boss_first + b]];
    }
    if (drop.regular_foes) out += " (any foe of this kind)";
    return out;
}

// --- Game thread -> render thread ---------------------------------------------------------------

struct LiveNpc {
    uint32_t agent_id = 0;
    uint32_t npc_id = 0;
    float x = 0, y = 0;
    bool quest = false;  // shows "!"
    bool boss = false;   // hostile boss
};

struct LiveEnemy {
    uint32_t agent_id = 0;
    float x = 0, y = 0;
    uint32_t level = 0;
};

struct LiveQuest {
    std::string name;  // English
    bool completed = false;
};

struct LiveObjective {
    uint32_t quest_id = 0;
    float x = 0, y = 0;
};

struct LiveChest {
    float x = 0, y = 0;
};

// A treasure opened just now (game thread -> render thread).
struct ChestEvent {
    std::string character;
    uint32_t map_id = 0;
    float x = 0, y = 0;
    int64_t time = 0;
};

struct Snapshot {
    uint32_t map_id = 0;
    int continent = -1;
    bool explorable = false;
    std::string character;
    carto::Bits bits;
    bool birds_eye = false;
    std::vector<LiveNpc> npcs;
    std::vector<LiveChest> chests;  // treasure chests in this area
    std::vector<LiveObjective> objectives;  // quests whose objective is on this map
    std::vector<uint32_t> quest_ids;
    std::vector<LiveEnemy> pre_enemies;  // hostile foes while in pre-Searing
    std::vector<LiveQuest> pre_quests;  // the quest log while in pre-Searing
    bool quest_log = false;
};

// Something the search found, in world map coordinates.
struct SearchHit {
    std::string label;
    uint32_t map_id = 0;
    ImVec2 world{};
    // For a marker set from the hit.
    uint32_t skill_id = 0;
    std::string boss;
    std::string item;
};

struct HoveredPreSpawn {
    std::string name;
    uint32_t map_id = 0;
    uint32_t level = 0;
    int spawns = 0;  // spawn spots of this kind in the area
};

struct HoveredPreGiver {
    const pre_searing::Giver* giver = nullptr;
    uint32_t map_id = 0;
    bool approx = false;
};

struct HoveredTrainer {
    const pre_searing_data::Trainer* trainer = nullptr;
    uint32_t map_id = 0;
    bool approx = false;
};

class WorldMap;
WorldMap* g_world_map = nullptr;
uint32_t g_next_marker = 0;  // set by easyQuest

class WorldMap final : public sdk::ModuleBase<WorldMapSettings> {
public:
    WorldMap() : ModuleBase("world_map") {}

    void __cdecl Initialize() override
    {
        if (const uintptr_t a = GW::Scanner::Find("\x8b\x45\xfc\xf7\x40\x10\x00\x00\x01\x00", "xxxxxxxxxx", 0xa)) outposts_patch_.SetPatch(a, "\xeb", 1);
        if (const uintptr_t a = GW::Scanner::Find("\x8b\xd8\x83\xc4\x10\x8b\xcb\x8b\xf3\xd1\xe9", "xxxxxxxxxxx", -0x5)) {
            carto_patch_.SetRedirect(a, reinterpret_cast<void*>(&AllCartographyFlags));
        }
        if (!outposts_patch_.IsValid() || !carto_patch_.IsValid()) {
            sdk::Log(sdk::LogLevel::Warn, id_, "world map reveal patches not found for this game version");
        }
        FindContinentPatch();
        PrepareTravelIconPatches();
        GW::UI::RegisterUIMessageCallback(&chest_entry_, GW::UI::UIMessage::kSendWorldAction, [this](GW::HookStatus*, GW::UI::UIMessage, void* wparam, void*) {
            const auto* p = static_cast<const GW::UI::UIPacket::kSendWorldAction*>(wparam);
            if (p && p->action_id == GW::WorldActionId::InteractGadget) OnInteract(p->agent_id);
        }, 0x500);
        initialized_ = true;
        g_world_map = this;
        ApplyReveal();
        ApplyRealmMap();
        ApplyTravelIcons();
    }

    void __cdecl Terminate() override
    {
        g_world_map = nullptr;
        GW::UI::RemoveUIMessageCallback(&chest_entry_);
        wiki_.Join();
        if (quote_thread_.joinable()) quote_thread_.join();
        if (stand_search_.valid()) stand_search_.wait();
        outposts_patch_.Reset();
        carto_patch_.Reset();
        const bool shown_other = view_continent_ >= 0 || travel_icons_hidden_;
        continent_patch_.Reset();
        view_continent_ = -1;
        for (auto& p : foreign_fog_patches_) p.Reset();
        foreign_fog_off_ = false;
        for (auto& p : travel_icon_patches_) p.Reset();
        travel_icons_hidden_ = false;
        if (shown_other && !revealed_) Redraw();
        map_texmod::Shutdown();
        realm_map_applied_ = false;
        if (revealed_) Redraw();
        initialized_ = false;
        revealed_ = false;
    }

    void __cdecl SaveSettings(sdk::SettingsWriter write, void* context) override
    {
        if (!options_owner_.empty()) settings_.char_options[options_owner_] = settings_.Options();
        ModuleBase::SaveSettings(write, context);
    }

    // The options belong to a character: keep the ones of the character just left, load the new one's. A
    // character without saved options starts from what is set now (the former shared options).
    void SwitchOptionsTo(const std::string& character)
    {
        if (character == options_owner_) return;
        if (!options_owner_.empty()) settings_.char_options[options_owner_] = settings_.Options();
        options_owner_ = character;
        const auto it = settings_.char_options.find(character);
        if (it != settings_.char_options.end()) settings_.SetOptions(it->second);
        else settings_.char_options[character] = settings_.Options();
        RequestSave();
    }

    void OnSettingsLoaded() override
    {
        if (enemy_list::Collapse(settings_.pre_spawns, [](const std::string& n) { return SpawnKind(n); }) > 0) RequestSave();  // marks of old versions: one per foe name
        options_owner_.clear();  // the loaded options are the ones of whoever was logged in last: re-attach on the next snapshot
        portals_dirty_ = true;
        if (initialized_) {
            ApplyReveal();
            ApplyRealmMap();
            ApplyTravelIcons();
        }
    }

    // Game thread: once per area, note where it sits on the world map and its travel portals;
    // once a second, what the world map needs from the game (explored squares, NPCs, quests).
    void __cdecl Update(float) override
    {
        if (realm_map_applied_ != settings_.realm_of_torment_map) ApplyRealmMap();  // the device was not there yet: try again
        const auto map = static_cast<uint32_t>(GW::Map::GetMapID());
        if (map != recorded_map_) {
            recorded_map_ = map;
            record_pending_ = true;
        }
        if (!map || !GW::Map::GetIsMapLoaded() || GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading) return;
        if (record_pending_) RecordMap(map);
        WatchChest(map);
        const auto now = Clock::now();
        if (now - last_snapshot_ < std::chrono::seconds(1)) return;
        last_snapshot_ = now;
        TakeGameSnapshot(map);
    }

    // Right-click on a boss marker: the wiki link menu, like the inventory's item menu. Caught here
    // because the game takes right-clicks on the world map before ImGui sees them.
    // Shift+click sets or removes a marker; the game would take the click too, so it is caught here.
    bool __cdecl WndProc(uint32_t message, uintptr_t wparam, intptr_t) override
    {
        if (message == WM_LBUTTONUP && std::exchange(eat_left_up_, false)) return true;
        if (message == WM_LBUTTONDOWN && (wparam & MK_SHIFT) && markers_clickable_ && !ImGui::GetIO().WantCaptureMouse) {
            marker_click_ = true;
            eat_left_up_ = true;
            return true;
        }
        if (message == WM_RBUTTONUP && std::exchange(eat_right_up_, false)) return true;
        if (message != WM_RBUTTONDOWN || !menu_target_ || ImGui::GetIO().WantCaptureMouse) return false;
        menu_request_ = menu_target_;
        eat_right_up_ = true;
        return true;
    }

    void __cdecl Draw(bool* visible) override
    {
        menu_target_.reset();
        markers_clickable_ = false;
        const bool marker_click = std::exchange(marker_click_, false);
        TakeRecordedMap();
        TakeSnapshot();
        // A map picked in the panel is for this stay: after travelling, M shows where you are again.
        if (view_continent_ >= 0 && static_cast<uint32_t>(GW::Map::GetMapID()) != view_map_) ShowContinent(-1, false);
        if (foreign_fog_off_ && view_continent_ < 0 && !GW::UI::GetIsWorldMapShowing()) SetForeignFogOff(false);
        if (!*visible || !GW::UI::GetIsWorldMapShowing()) return;
        ctx_ = GW::Map::GetWorldMapContext();
        if (!ctx_) return;
        GW::UI::Frame* frame = GW::UI::GetFrameById(ctx_->frame_id);
        if (!frame || !frame->IsVisible()) return;
        GW::UI::Frame* root = GW::UI::GetRootFrame();
        const auto* vp = ImGui::GetMainViewport();
        const auto tl = frame->position.GetContentTopLeft(root);
        const auto br = frame->position.GetContentBottomRight(root);
        if (!std::isfinite(tl.x) || br.x <= tl.x) return;
        min_ = ImVec2(tl.x + vp->Pos.x, tl.y + vp->Pos.y);
        max_ = ImVec2(br.x + vp->Pos.x, br.y + vp->Pos.y);
        if (ctx_->bottom_right.x <= ctx_->top_left.x || ctx_->bottom_right.y <= ctx_->top_left.y) return;
        continent_ = static_cast<int>(ctx_->continent);
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        mouse_on_map_ = Inside(mouse) && !(settings_.show_panel && mouse.x >= panel_min_.x && mouse.y >= panel_min_.y && mouse.x <= panel_max_.x &&
                                           mouse.y <= panel_max_.y);

        RefreshCarto();
        if (!settings_.show_panel) hovered_hit_ = -1;
        auto* d = ImGui::GetBackgroundDrawList();
        d->PushClipRect(min_, max_, true);
        tooltip_.clear();
        hovered_boss_ = nullptr;
        hovered_green_.reset();
        hovered_collector_.reset();
        hovered_collectors_.clear();
        hovered_giver_.reset();
        hovered_pre_giver_.reset();
        hovered_pre_spawn_.reset();
        hovered_trainer_.reset();
        hovered_marker_ = -1;
        if (settings_.show_mission_paths || settings_.show_area_paths) DrawPaths(d);
        if (settings_.show_fog || settings_.show_glitch_only || settings_.show_uncoverable) DrawFog(d);
        DrawAreas(d);
        if (settings_.show_stand_squares) DrawStandSquares(d);
        if (settings_.show_portals) DrawPortals(d);
        if (settings_.show_routes) DrawRoutes(d);
        if (settings_.show_minimap_custom) DrawMinimapCustom(d);
        if (settings_.show_greens) DrawGreens(d);
        if (settings_.show_elites) DrawElites(d);
        hovered_traders_.clear();
        if (settings_.show_traders) DrawTraders(d);
        if (settings_.show_collectors) DrawCollectors(d);
        if (settings_.show_chests) DrawChests(d);
        if (settings_.show_quest_givers) DrawQuestGivers(d);
        if (settings_.show_pre_spawns) DrawPreSpawns(d);
        if (settings_.show_pre_givers) DrawPreGivers(d);
        if (settings_.show_quests) DrawQuests(d);
        if (settings_.show_markers) DrawMarkers(d);
        DrawSearchHits(d);
        if (settings_.show_player) DrawPlayer(d);
        d->PopClipRect();
        markers_clickable_ = settings_.show_markers && mouse_on_map_;
        if (marker_click && markers_clickable_) ClickMarker();

        if (settings_.show_panel) DrawPanel();
        if (mouse_on_map_ && hovered_boss_) menu_target_ = WikiMenu{hovered_boss_->boss_name, static_cast<uint32_t>(hovered_boss_->map_id)};
        else if (mouse_on_map_ && !hovered_traders_.empty()) menu_target_ = WikiMenu{{}, hovered_traders_.front().map_id, hovered_traders_};
        else if (mouse_on_map_ && hovered_green_) menu_target_ = WikiMenu{std::string(hovered_green_->boss), hovered_green_->map_id};
        else if (mouse_on_map_ && !hovered_collectors_.empty()) menu_target_ = WikiMenu{{}, hovered_collectors_.front().map_id, {}, hovered_collectors_};
        else if (mouse_on_map_ && hovered_giver_) menu_target_ = hovered_giver_;
        if (menu_request_) {
            menu_ = *std::exchange(menu_request_, std::nullopt);
            if (!menu_.traders.empty()) RefreshQuotes();
            ImGui::OpenPopup(kWikiMenuId);
        }
        if (mouse_on_map_ && !ImGui::IsPopupOpen(kWikiMenuId)) {
            if (hovered_trainer_) DrawTrainerTooltip(*hovered_trainer_);
            else if (hovered_pre_giver_) DrawPreGiverTooltip(*hovered_pre_giver_);
            else if (hovered_pre_spawn_) DrawPreSpawnTooltip(*hovered_pre_spawn_);
            else if (hovered_boss_) DrawBossTooltip(*hovered_boss_);
            else if (hovered_green_) DrawGreenTooltip(*hovered_green_);
            else if (hovered_collector_) {
                const auto& h = *hovered_collector_;
                const char* where = !h.approx ? "" : h.c->has_spot ? "Spot from the wiki's map: approximate.\n" : "Somewhere in this area.\n";
                collector_card::Tooltip(*h.c, game_text::MapName(h.map_id), std::string(where) + "Right-click: items and wiki links");
            }
            else if (!tooltip_.empty()) ImGui::SetTooltip("%s", tooltip_.c_str());
        }
        DrawWikiMenu();
    }

    void __cdecl DrawSettings() override
    {
        auto& s = settings_;
        bool c = false;
        if (ui::CheckboxHelp(TR("Reveal all outposts and areas"), &s.reveal_all,
                             TR("Shows every outpost and explorable area on the world map, also ones this character has not visited. "
                             "Same memory patch as GWToolbox; switched off again with this box or when the module is disabled."))) {
            ApplyReveal();
            c = true;
        }
        if (s.reveal_all && !(outposts_patch_.IsValid() && carto_patch_.IsValid())) {
            ImGui::TextColored(ui::ToVec4(ui::color::Warning), TR("Not available: the patch locations were not found in this game version."));
        }
        {
            auto& modules = Modules();
            if (ui::CheckboxHelp(TR("In-game Mission Maps (texture mod)"), &modules.GetProfile().launcher.igmm,
                                 TR("Replaces the mission map images with the IGMM texture mod. Loaded when Guild Wars is started with Play in the launcher, "
                                    "so it applies from the next game start."))) {
                modules.MarkProfileDirty();
            }
            // gMod reads its mod list once, when Play starts the game: a change now only applies after a restart.
            static const bool igmm_at_start = modules.GetProfile().launcher.igmm;
            if (modules.GetProfile().launcher.igmm != igmm_at_start)
                ImGui::TextColored(ui::ToVec4(ui::color::Warning), "%s",
                                   TR("Restart Guild Wars with Play in the launcher for the mission maps to change."));
        }
        c |= ui::CheckboxHelp(TR("Panel on the world map"), &s.show_panel, TR("Layer switches, exploration progress and a search, in the top right corner of the world map."));
        c |= ImGui::Checkbox(TR("Names of outposts"), &s.show_outpost_names);
        c |= ImGui::Checkbox(TR("Names of explorable areas"), &s.show_explorable_names);
        c |= ImGui::Checkbox(TR("Highlight areas you have not unlocked"), &s.highlight_locked);
        c |= ImGui::Checkbox(TR("Mark your position"), &s.show_player);
        c |= ImGui::Checkbox(TR("Ctrl+click an outpost name to travel there"), &s.ctrl_click_travel);
        c |= ui::ColorEdit(TR("Locked area color"), &s.locked_color);
        if (ui::CheckboxHelp(TR("Realm of Torment world map"), &s.realm_of_torment_map,
                             TR("Replaces the world map of the Realm of Torment with a redrawn one (formerly the separate texture mod "
                             "Realm_of_Torment_New_Map). Images by that_shaman, texmod conversion by Jnv."))) {
            ApplyRealmMap();
            c = true;
        }
        if (ui::CheckboxHelp(TR("Hide the ship and Asura gate icons"), &s.hide_travel_icons,
                             TR("Removes the ship (travel to another continent) and the Asura gate (travel to the Eye of the North) from "
                             "the game's world map. Pick another continent in the panel on the world map instead and Ctrl+click an outpost there."))) {
            ApplyTravelIcons();
            c = true;
        }
        HardModeCheckbox();

        ImGui::SeparatorText(TR("Exploration (cartography)"));
        c |= ui::CheckboxHelp(TR("Unexplored squares"), &s.show_fog,
                              TR("Shades every square of the continent you are on that you have not uncovered yet and that some reachable "
                              "ground can uncover (data baked from the game's map files by GWToolbox's Cartographer). The game only "
                              "keeps this for the continent you are on."));
        c |= ui::CheckboxHelp(TR("Squares only a gate glitch uncovers"), &s.show_glitch_only,
                              TR("Squares no normal walk can uncover: only shadow stepping through a travel portal reaches ground near them."));
        c |= ui::CheckboxHelp(TR("Squares nothing uncovers"), &s.show_uncoverable, TR("Unexplored squares next to ground that cannot credit them (past a map's boundary)."));
        c |= ui::CheckboxHelp(TR("Exploration per area"), &s.show_progress,
                              TR("Labels each explorable area with how much of the ground it can uncover you have explored. Reads the "
                              "area's map from Gw.dat once."));
        c |= ui::CheckboxHelp(TR("Squares worth standing in"), &s.show_stand_squares,
                              TR("On the map you are in: squares of walkable ground that would still uncover something, brighter the more "
                              "they uncover. The best one (most uncovered per step) pulses."));
        ImGui::BeginDisabled(!s.show_stand_squares);
        c |= ImGui::Checkbox(TR("Path to the best square"), &s.show_stand_route);
        ImGui::EndDisabled();
        c |= ui::ColorEdit(TR("Unexplored color"), &s.fog_color);

        ImGui::SeparatorText(TR("Paths"));
        c |= ui::CheckboxHelp(TR("Walkable ground of missions"), &s.show_mission_paths,
                              TR("Draws the walkable ground of every mission on the continent, read from the game's Gw.dat, so its paths "
                              "show before you have played it."));
        c |= ui::CheckboxHelp(TR("Walkable ground of all explorable areas"), &s.show_area_paths, TR("The same for explorable areas and dungeons."));
        c |= ui::ColorEdit(TR("Mission ground color"), &s.path_color);
        c |= ui::ColorEdit(TR("Area ground color"), &s.area_path_color);
        c |= ui::CheckboxHelp(TR("Travel portals"), &s.show_portals,
                              TR("Portals are recorded whenever you enter an area with GWR SAK running. Hover one to see the two areas it "
                              "connects; a grey portal leads to an area you have not entered yet."));
        c |= ui::CheckboxHelp(TR("Routes from the Mission Map"), &s.show_routes,
                              TR("Draws the route lines you laid out on the Mission Map (needs the Mission Map module)."));
        ImGui::BeginDisabled(!s.show_routes);
        c |= ImGui::SliderFloat(TR("Route line thickness"), &s.route_thickness, 1.0f, 6.0f, "%.1f");
        ImGui::EndDisabled();
        c |= ui::CheckboxHelp(TR("Your markers and lines from the Minimap"), &s.show_minimap_custom,
                              TR("Draws the markers and lines you added on the Minimap (Shift+click, Shift+drag), on the map they belong "
                              "to; ones set for every map show on the map you are in (needs the Minimap module)."));
        size_t portal_count = 0;
        for (const auto& m : s.known_maps) portal_count += m.portals.size();
        ImGui::TextDisabled(TR("%zu areas and %zu portals recorded so far."), s.known_maps.size(), portal_count);

        ImGui::SeparatorText(TR("Quests"));
        c |= ImGui::Checkbox(TR("Quest objectives (click one to make it your active quest)"), &s.show_quests);
        c |= ui::CheckboxHelp(TR("Path to the active quest"), &s.show_quest_route, TR("On your current map: the walkable path to the active quest's marker."));
        c |= QuestColorEditors();
        c |= ui::CheckboxHelp(TR("Quest givers"), &s.show_quest_givers,
                              TR("NPCs with a quest to offer (a \"!\" over their head). The game only says so for NPCs near you, so a quest "
                              "giver shows on the world map once this character has been in its area; it goes away once you have "
                              "taken its quest."));
        c |= ui::CheckboxHelp(TR("Pre-Searing quest givers"), &s.show_pre_givers,
                              TR("A figure at each quest giver of pre-Searing Ascalon once you have found the NPC. Green: has a quest you can take, "
                                 "yellow: quest under way, red: nothing available yet, grey: all done."));
        c |= ui::CheckboxHelp(TR("Also show NPCs not found yet"), &s.show_pre_unfound,
                              TR("Quest givers and trainers you have not met yet are drawn semi-transparent in the middle of their area. "
                                 "Off: a marker appears only at the exact spot once you have found the NPC."));
        c |= ui::CheckboxHelp(TR("Pre-Searing skill trainers"), &s.show_pre_trainers,
                              TR("A disc with the profession's letters at each skill trainer of pre-Searing Ascalon; a white ring means the trainer also teaches your secondary profession. Hover for the skills."));
        c |= ui::CheckboxHelp(TR("Pre-Searing enemy spawns"), &s.show_pre_spawns,
                              TR("A dot where a kind of enemy of pre-Searing Ascalon was seen to spawn (one per kind, e.g. Charr, not per variant, and one per radar radius), one colour per kind. "
                                 "The spots fill in while you play through an area; hover a dot for the name and level. The Enemies window lists them per area."));
        ImGui::TextDisabled(TR("Seen: %zu enemy spawns in pre-Searing."), s.pre_spawns.size());
        if (ImGui::SmallButton(TR("Forget enemy spawns"))) {
            s.pre_spawns.clear();
            c = true;
        }
        ImGui::TextDisabled(TR("Remembered: %zu quest givers, %zu objective spots, %zu boss spots."), s.quest_givers.size(), s.quest_objectives.size(), s.bosses.size());
        if (ImGui::SmallButton(TR("Forget quest givers"))) {
            s.quest_givers.clear();
            c = true;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(TR("Forget objective spots"))) {
            s.quest_objectives.clear();
            c = true;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(TR("Forget boss spots"))) {
            s.bosses.clear();
            c = true;
        }

        ImGui::SeparatorText(TR("Traders"));
        c |= ui::CheckboxHelp(TR("Traders"), &s.show_traders,
                              TR("Merchants, material, rare material, rune, dye and scroll traders, Xunlai agents, weaponsmiths, armorers "
                              "and skill trainers, remembered where you have seen them (for every character). Zoomed out, one coin per "
                              "outpost; zoomed in, one badge per trader. Right-click for what it trades."));
        ImGui::BeginDisabled(!s.show_traders);
        c |= TraderKindFilter(&s.trader_kinds);
        c |= ui::CheckboxHelp(TR("Current prices in the right-click menu"), &s.trader_prices,
                              TR("Loads the trader prices of Kamadan from kamadan.gwtoolbox.com (every 10 minutes while the menu is used) "
                              "and lists what material, rare material, rune and dye traders charge and pay."));
        ImGui::EndDisabled();
        ImGui::TextDisabled(TR("Remembered: %zu traders."), s.traders.size());
        ImGui::SameLine();
        if (ImGui::SmallButton(TR("Forget traders"))) {
            s.traders.clear();
            c = true;
        }

        ImGui::SeparatorText(TR("Collectors"));
        c |= ui::CheckboxHelp(TR("Collectors"), &s.show_collectors,
                              TR("NPCs who trade trophies for weapons, armor, kits, food and more, as a bag, from the Guild Wars Wiki's "
                              "collector lists and area maps (approximate until you have seen the collector with GWR SAK running, "
                              "then exact). Zoomed out, one bag per area; zoomed in, one per collector. Hover for what it collects."));
        ImGui::BeginDisabled(!s.show_collectors);
        c |= CollectorFilter();
        ImGui::EndDisabled();
        ImGui::TextDisabled(TR("Seen: %zu collectors."), s.collectors.size());
        ImGui::SameLine();
        if (ImGui::SmallButton(TR("Forget collector spots"))) {
            s.collectors.clear();
            c = true;
        }

        ImGui::SeparatorText(TR("Monthly chests"));
        c |= ui::CheckboxHelp(TR("Monthly chests"), &s.show_chests,
                              TR("The Nightfall treasures (Buried Treasure, Do Not Touch, Treasure Chest) that each character can open about once "
                              "a month. Hover a chest to see when this character last opened it. Opening is noted when you click a "
                              "chest and stand next to it with GWR SAK running."));

        ImGui::SeparatorText(TR("Your markers"));
        c |= ui::CheckboxHelp(TR("Your markers"), &s.show_markers,
                              TR("Shift+click the world map to set a marker: on a spot, on an elite skill or on a green item (that boss, "
                              "with its elite and items). Shift+click a marker to remove it; right-click a boss for the same. easyQuest "
                              "guides you to them, always the nearest first, with only reputation bounties and blessings on the way. "
                              "The panel on the world map lists them with their area, elite skill and items."));
        ImGui::TextDisabled(TR("%zu markers set."), s.markers.size());

        ImGui::SeparatorText(TR("Green items"));
        c |= ui::CheckboxHelp(TR("Unique (green) items"), &s.show_greens,
                              TR("Each boss that drops a unique item gets a green ring where it stands (hover it for the items), with the "
                              "items' names when zoomed in: seen with GWR SAK running, from the elite boss list, else from the "
                              "Guild Wars Wiki's map of the area (close, not exact). From the wiki lists of unique items by drop location."));
        ImGui::BeginDisabled(!s.show_greens);
        c |= ImGui::Checkbox(TR("Only items for my professions"), &s.greens_my_professions);
        ImGui::EndDisabled();

        ImGui::SeparatorText(TR("Elite skill capture locations"));
        c |= ImGui::Checkbox(TR("Show elite bosses"), &s.show_elites);
        ImGui::BeginDisabled(!s.show_elites);
        c |= ui::CheckboxHelp(TR("Hide elites this character already has"), &s.hide_captured_elites,
                              TR("Only checks skills of your current primary and secondary profession."));
        c |= ui::CheckboxHelp(TR("Only elites not unlocked on this account"), &s.only_locked_elites,
                              TR("Hides every elite that any character of this account has already captured or unlocked."));
        c |= ui::CheckboxHelp(TR("Skill icons"), &s.elite_skill_icons,
                              TR("Shows each boss as the icon of its elite skill, read from the game's Gw.dat. Off, or while an icon "
                              "is still loading, the boss is a diamond in profession colour."));
        ImGui::BeginDisabled(!s.elite_skill_icons);
        c |= ImGui::Checkbox(TR("Frame icons in profession colour"), &s.elite_profession_frame);
        ImGui::EndDisabled();
        c |= ui::CheckboxHelp(TR("Skills and drops from the wiki"), &s.elite_wiki_details,
                              TR("Hovering a boss loads its page from wiki.guildwars.com (only the boss name is sent) and lists every skill "
                              "it uses - the ones you can take with Signet of Capture are highlighted - and the items it drops."));
        c |= ProfessionFilter(&s.elite_professions);
        for (int i = 0; i < 4; ++i) {
            if (i) ImGui::SameLine();
            bool on = (s.elite_campaigns >> i) & 1;
            if (ImGui::Checkbox(kCampaigns[i], &on)) {
                s.elite_campaigns ^= 1u << i;
                c = true;
            }
        }
        ImGui::EndDisabled();
        ImGui::TextDisabled(TR("Open the world map with M. Hover an elite boss for skills, drops and notes."));
        if (c) RequestSave();
    }

private:
    // --- Coordinates ------------------------------------------------------------------------------

    [[nodiscard]] ImVec2 ToScreen(float wx, float wy) const
    {
        const float vw = ctx_->bottom_right.x - ctx_->top_left.x, vh = ctx_->bottom_right.y - ctx_->top_left.y;
        return ImVec2(min_.x + (wx - ctx_->top_left.x) / vw * (max_.x - min_.x), min_.y + (wy - ctx_->top_left.y) / vh * (max_.y - min_.y));
    }
    [[nodiscard]] ImVec2 ToScreen(ImVec2 w) const { return ToScreen(w.x, w.y); }

    [[nodiscard]] bool Inside(ImVec2 p) const { return p.x >= min_.x && p.y >= min_.y && p.x <= max_.x && p.y <= max_.y; }

    [[nodiscard]] float PixelsPerUnit() const { return (max_.x - min_.x) / (ctx_->bottom_right.x - ctx_->top_left.x); }

    // Whether a world rectangle overlaps what the world map shows.
    [[nodiscard]] bool InView(float x0, float y0, float x1, float y1) const
    {
        return x1 >= ctx_->top_left.x && x0 <= ctx_->bottom_right.x && y1 >= ctx_->top_left.y && y0 <= ctx_->bottom_right.y;
    }

    [[nodiscard]] bool OnContinent(uint32_t map_id) const
    {
        const auto* info = GW::Map::GetMapInfo(static_cast<MapID>(map_id));
        return info && static_cast<int>(info->continent) == continent_;
    }

    // World position of game point (0, 0) of an area: live for the current one, else as recorded,
    // else from the area's map file in Gw.dat (read on demand).
    [[nodiscard]] bool Origin(uint32_t map_id, ImVec2* origin) const
    {
        if (map_id == static_cast<uint32_t>(GW::Map::GetMapID()) && mg::GamePosToWorldMap(0, 0, origin)) return true;
        if (const KnownMap* known = FindKnown(map_id)) {
            *origin = ImVec2(known->origin_x, known->origin_y);
            return true;
        }
        ImVec2 bmin, bmax;
        const auto file = map_files::Get(map_id);
        if (!file || !mg::WorldMapBounds(map_id, &bmin, &bmax)) return false;
        *origin = ImVec2(bmin.x - file->min_x / kGwinchesPerUnit, bmin.y + file->max_y / kGwinchesPerUnit + 1.0f);
        return true;
    }

    [[nodiscard]] static ImVec2 GameToWorld(ImVec2 origin, float gx, float gy) { return ImVec2(gx / kGwinchesPerUnit + origin.x, -gy / kGwinchesPerUnit + origin.y); }

    // --- Reveal patches ---------------------------------------------------------------------------

    void ApplyReveal()
    {
        const bool want = settings_.reveal_all && outposts_patch_.IsValid() && carto_patch_.IsValid();
        if (want == revealed_) return;
        outposts_patch_.TogglePatch(want);
        carto_patch_.TogglePatch(want);
        revealed_ = want;
        Redraw();
    }

    // Realm of Torment texture mod: swaps the map's two tiles while the game draws them.
    void ApplyRealmMap()
    {
        const bool want = settings_.realm_of_torment_map;
        if (!map_texmod::SetEnabled(want)) return;  // no Direct3D device yet; Update retries
        if (realm_map_applied_ == want) return;
        realm_map_applied_ = want;
        Redraw();
    }

    // --- Map picker: which continent the game's world map shows ------------------------------------
    //
    // The game opens its world map (frame 0x95) with the continent of the map you are on
    // (GmMapWindow, Gw.exe 0x4EB78A: GetMapInfo(current map)->continent is pushed as the create
    // parameter, and the frame keeps it in WorldMapContext::continent). The patch turns that read
    // ("mov eax,[eax+4]; push eax") into "push <continent>; nop; nop"; reopening the map applies it.

    void FindContinentPatch()
    {
        // call GetCurrentMapId; push eax; call GetMapInfo; push 0; mov eax,[eax+4]; push eax; push <proc>; push 95h; push 0A0h
        constexpr char kPattern[] = "\x50\xE8\x00\x00\x00\x00\x6A\x00\x8B\x40\x04\x50\x68\x00\x00\x00\x00\x68\x95\x00\x00\x00\x68\xA0\x00\x00\x00";
        const uintptr_t a = GW::Scanner::Find(kPattern, "xx????xxxxxxx????xxxxxxxxxx", 8);
        if (a && std::memcmp(reinterpret_cast<const void*>(a), "\x8B\x40\x04\x50", 4) == 0) continent_patch_addr_ = a;
        else sdk::Log(sdk::LogLevel::Warn, id_, "world map continent patch not found for this game version");

        // The explored squares the game keeps (WorldContext 0x5A4/0x5B4) are those of the continent
        // you are on, but the map view applies them to whatever continent it shows. On another
        // continent the grid differs: GmMapView.cpp asserts "worldMapDims.x == mapDims.x *
        // DXT_BLOCK_SIZE" when it darkens the tiles (crash on the Battle Isles), and GmMapWindow.cpp
        // asserts "blockPos < mapDims" when it asks whether a spot is explored. While another
        // continent is shown these three answer "all explored" instead (Gw.exe build 2026-11-06):
        //  - 0x551DC0 darkens the map tiles of unexplored squares (thiscall, 16-byte rect): ret 10h,
        //  - 0x545F60 is a spot explored (cdecl): mov eax,1; ret,
        //  - 0x54FD70 which of the 3x3 squares around one are explored, for the fog edge (cdecl): 0x1FF.
        struct FogPatch {
            const char* pattern;
            const char* mask;
            const char* bytes;
            size_t size;
        };
        constexpr FogPatch kFog[] = {
            {"\x55\x8B\xEC\x81\xEC\x90\x00\x00\x00\x53\x8B\xD9\x56\x89\x5D\xE4\xE8\x00\x00\x00\x00\x8B\x4B\x08\x8B\x73\x0C\x0F\xAF\x73\x10",
             "xxxxxxxxxxxxxxxxx????xxxxxxxxxx", "\xC2\x10\x00", 3},
            {"\x55\x8B\xEC\x51\x57\xE8\x00\x00\x00\x00\x8B\xF8\x83\x3F\x00\x75\x0A\xB8\x01\x00\x00\x00\x5F\x8B\xE5\x5D\xC3",
             "xxxxxx????xxxxxxxxxxxxxxxxx", "\xB8\x01\x00\x00\x00\xC3", 6},
            {"\x55\x8B\xEC\x8B\x55\x08\x83\xEC\x10\x83\x7A\x08\x00\x75\x06\x33\xC0\x8B\xE5\x5D\xC3\x8B\x45\x0C\x53\x8B\x5D\x14\x56\x8B\x30\x4B",
             "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx", "\xB8\xFF\x01\x00\x00\xC3", 6},
        };
        static_assert(std::size(kFog) == std::tuple_size_v<decltype(foreign_fog_patches_)>);
        bool all = true;
        for (size_t i = 0; i < std::size(kFog); ++i) {
            const uintptr_t at = GW::Scanner::Find(kFog[i].pattern, kFog[i].mask, 0);
            if (at) foreign_fog_patches_[i].SetPatch(at, kFog[i].bytes, kFog[i].size);
            else all = false;
        }
        if (!all) {
            // Without them another continent can crash the game: offer no picker.
            for (auto& p : foreign_fog_patches_) p.Reset();
            continent_patch_addr_ = 0;
            sdk::Log(sdk::LogLevel::Warn, id_, "world map fog patches not found for this game version, map picker off");
        }
    }

    void SetForeignFogOff(bool off)
    {
        if (off == foreign_fog_off_) return;
        for (auto& p : foreign_fog_patches_) p.TogglePatch(off);
        foreign_fog_off_ = off;
    }

    // c: a GW::Continent, or -1 for the continent you are on.
    // redraw = false (after a map change): a map still open on another continent keeps its fog
    // patches until it is closed (Draw).
    void ShowContinent(int c, bool redraw = true)
    {
        if (c == view_continent_) return;
        continent_patch_.Reset();
        view_continent_ = -1;
        if (c >= 0 && continent_patch_addr_) {
            const char bytes[4] = {'\x6A', static_cast<char>(c), '\x90', '\x90'};
            continent_patch_.SetPatch(continent_patch_addr_, bytes, sizeof(bytes));
            if (continent_patch_.TogglePatch(true) || continent_patch_.GetIsActive()) {
                view_continent_ = c;
                view_map_ = static_cast<uint32_t>(GW::Map::GetMapID());
                SetForeignFogOff(true);  // before the map is rebuilt
            }
        }
        if (!redraw) return;
        // Back home: the fog returns right before the game thread rebuilds the map, not while the
        // other continent's map is still open.
        if (view_continent_ < 0 && foreign_fog_off_) {
            GW::GameThread::Enqueue([this] {
                if (view_continent_ < 0) SetForeignFogOff(false);
            });
        }
        Redraw();
    }

    [[nodiscard]] bool CanPickContinent() const
    {
        if (!continent_patch_addr_) return false;
        const auto* here = GW::Map::GetMapInfo();
        return here && here->region != GW::Region_Presearing;  // pre-Searing has a world map of its own
    }

    void DrawContinentPicker()
    {
        if (!CanPickContinent()) return;
        const auto* here = GW::Map::GetMapInfo();
        const int home = here ? static_cast<int>(here->continent) : -1;
        const char* shown = nullptr;
        for (const auto& k : kContinents) {
            if (static_cast<int>(k.continent) == continent_) shown = TR(k.name);
        }
        ImGui::SetNextItemWidth(170.0f);
        if (ImGui::BeginCombo(TR("Map##wm_continent"), shown ? shown : "?")) {
            for (const auto& k : kContinents) {
                const int c = static_cast<int>(k.continent);
                const std::string label = c == home ? TRF("{} (you are here)", TR(k.name)) : std::string(TR(k.name));
                if (ImGui::Selectable(label.c_str(), c == continent_) && c != continent_) ShowContinent(c == home ? -1 : c);
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", TR("Shows the world map of another continent. Ctrl+click an outpost name there to travel to it, "
                                       "no ship needed. After the next map change M shows where you are again."));
        }
    }

    // Ship and Asura gate icons: the game skips a map flagged 0x20 when it builds the icons.
    void PrepareTravelIconPatches()
    {
        size_t i = 0;
        const auto prepare = [&](uint32_t map_id, bool gate) {
            auto* info = GW::Map::GetMapInfo(static_cast<MapID>(map_id));
            auto& patch = travel_icon_patches_[i++];
            // Only what this was written against: a picture-only entry, still shown on the world map.
            if (!info || info->type != GW::RegionType::DevRegion || (info->flags & kNotOnWorldMap)) {
                sdk::Log(sdk::LogLevel::Warn, id_, "world map travel icon {} not as expected, left alone", map_id);
                return;
            }
            uint32_t flags = info->flags | kNotOnWorldMap;
            if (gate) flags &= ~kIconOfOtherMap;
            patch.SetPatch(reinterpret_cast<uintptr_t>(&info->flags), reinterpret_cast<const char*>(&flags), sizeof(flags));
        };
        for (const uint32_t m : kShipIcons) prepare(m, false);
        for (const uint32_t m : kAsuraGateIcons) prepare(m, true);
    }

    void ApplyTravelIcons()
    {
        const bool want = settings_.hide_travel_icons;
        if (want == travel_icons_hidden_) return;
        for (auto& p : travel_icon_patches_) {
            if (p.IsValid()) p.TogglePatch(want);
        }
        travel_icons_hidden_ = want;
        Redraw();
    }

    // The world map caches what it shows; closing and reopening it picks up the patch.
    static void Redraw()
    {
        GW::GameThread::Enqueue([] {
            const auto* ctx = GW::Map::GetWorldMapContext();
            GW::UI::Frame* frame = ctx && GW::UI::GetIsWorldMapShowing() ? GW::UI::GetFrameById(ctx->frame_id) : nullptr;
            if (frame && GW::UI::DestroyUIComponent(frame)) GW::UI::Keypress(GW::UI::ControlAction_OpenWorldMap);
        });
    }

    // --- Game thread ------------------------------------------------------------------------------

    void RecordMap(uint32_t map)
    {
        const auto* ctx = GW::GetMapContext();
        ImVec2 origin;
        if (!ctx || !ctx->props || !mg::GamePosToWorldMap(0, 0, &origin)) return;
        KnownMap known{map, origin.x, origin.y, {}};
        for (const GW::MapProp* prop : ctx->props->propArray) {
            ImVec2 w;
            if (IsTravelPortal(prop) && mg::GamePosToWorldMap(prop->position.x, prop->position.y, &w)) known.portals.push_back({prop->prop_index, w.x, w.y});
        }
        record_pending_ = false;
        std::scoped_lock lock(recorded_mutex_);
        recorded_ = std::move(known);
    }

    // You told the game to interact with a treasure chest: it counts as opened once you stand next to it.
    // Unverified in game: gadget names and the interaction range.
    void OnInteract(uint32_t agent_id)
    {
        const auto* a = GW::Agents::GetAgentByID(agent_id);
        if (!a || !a->GetIsGadgetType() || !FindTreasure(static_cast<uint32_t>(GW::Map::GetMapID()))) return;
        if (!IsTreasureName(game_text::AgentName(agent_id, game_text::kEnglish))) return;
        chest_agent_ = agent_id;
        chest_since_ = Clock::now();
    }

    void WatchChest(uint32_t map)
    {
        if (!chest_agent_) return;
        const auto* a = GW::Agents::GetAgentByID(chest_agent_);
        const auto* me = GW::Agents::GetControlledCharacter();
        if (!a || !me || Clock::now() - chest_since_ > std::chrono::seconds(30)) {
            chest_agent_ = 0;
            return;
        }
        const float dx = a->pos.x - me->pos.x, dy = a->pos.y - me->pos.y;
        if (dx * dx + dy * dy > 350.0f * 350.0f) return;
        chest_agent_ = 0;
        const wchar_t* name = GW::PlayerMgr::GetPlayerName();
        if (!name || !*name) return;
        ChestEvent e{text::Narrow(name), map, a->pos.x, a->pos.y,
                     std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count()};
        std::scoped_lock lock(chest_mutex_);
        chest_events_.push_back(std::move(e));
    }

    void TakeGameSnapshot(uint32_t map)
    {
        Snapshot s;
        s.map_id = map;
        if (const auto* info = GW::Map::GetMapInfo()) s.continent = static_cast<int>(info->continent);
        s.explorable = GW::Map::GetInstanceType() == GW::Constants::InstanceType::Explorable;
        if (const wchar_t* name = GW::PlayerMgr::GetPlayerName(); name && *name) s.character = text::Narrow(name);
        if (const auto* world = GW::GetWorldContext()) {
            const auto* bits = reinterpret_cast<const uint32_t*>(world->cartographed_areas.m_buffer);
            const auto count = static_cast<uint32_t>(world->cartographed_areas.size());
            if (bits && count && world->h05B4[0] && world->h05B4[1]) {
                s.bits.words.assign(bits, bits + count);
                s.bits.width = world->h05B4[0];
                s.bits.height = world->h05B4[1];
            }
        }
        s.birds_eye = GW::Effects::GetPlayerEffectBySkillId(kBirdsEyeView) != nullptr;
        if (const auto* agents = GW::Agents::GetAgentArray()) {
            const auto* pre_info = GW::Map::GetMapInfo();
            const bool in_pre = pre_info && pre_info->region == GW::Region_Presearing && s.explorable;
            for (const GW::Agent* a : *agents) {
                const auto* l = a ? a->GetAsAgentLiving() : nullptr;
                if (!l || l->IsPlayer() || l->GetIsDead() || !std::isfinite(l->pos.x) || !std::isfinite(l->pos.y)) continue;
                const bool enemy = l->allegiance == GW::Constants::Allegiance::Enemy;
                LiveNpc n{l->agent_id, l->player_number, l->pos.x, l->pos.y, !enemy && l->GetHasQuest(), enemy && l->GetHasBossGlow()};
                if (enemy && in_pre) s.pre_enemies.push_back({l->agent_id, l->pos.x, l->pos.y, l->level});
                if (enemy && !n.boss) continue;
                s.npcs.push_back(n);
            }
        }
        if (FindTreasure(map)) {
            if (const auto* agents = GW::Agents::GetAgentArray()) {
                for (const GW::Agent* a : *agents) {
                    if (!a || !a->GetIsGadgetType() || !std::isfinite(a->pos.x) || !std::isfinite(a->pos.y)) continue;
                    if (IsTreasureName(game_text::AgentName(a->agent_id, game_text::kEnglish))) s.chests.push_back({a->pos.x, a->pos.y});
                }
            }
        }
        if (GW::QuestLog* log = GW::QuestMgr::GetQuestLog(); log && log->valid()) {
            s.quest_log = true;
            const auto* here_info = GW::Map::GetMapInfo();
            const bool pre = here_info && here_info->region == GW::Region_Presearing;
            for (GW::Quest& q : *log) {
                s.quest_ids.push_back(static_cast<uint32_t>(q.quest_id));
                if (pre && q.name) s.pre_quests.push_back({game_text::Decode(q.name, game_text::kEnglish), q.IsCompleted()});
                if (static_cast<uint32_t>(q.map_to) == map && std::isfinite(q.marker.x) && std::isfinite(q.marker.y) && (q.marker.x != 0 || q.marker.y != 0)) {
                    s.objectives.push_back({static_cast<uint32_t>(q.quest_id), q.marker.x, q.marker.y});
                }
            }
        }
        std::scoped_lock lock(snapshot_mutex_);
        snapshot_ = std::move(s);
    }

    // --- Render thread: take over what the game thread saw ----------------------------------------

    void TakeRecordedMap()
    {
        std::optional<KnownMap> taken;
        {
            std::scoped_lock lock(recorded_mutex_);
            taken.swap(recorded_);
        }
        if (!taken) return;
        auto& maps = settings_.known_maps;
        const auto it = std::ranges::find(maps, taken->map_id, &KnownMap::map_id);
        if (it == maps.end()) {
            maps.push_back(std::move(*taken));
        }
        else {
            // Portals could not be seen yet the first time (e.g. recorded in an older version): keep the fuller list.
            const bool same = it->origin_x == taken->origin_x && it->origin_y == taken->origin_y && it->portals.size() >= taken->portals.size();
            if (same) return;
            if (taken->portals.size() < it->portals.size()) taken->portals = std::move(it->portals);
            *it = std::move(*taken);
        }
        portals_dirty_ = true;
        RequestSave();
    }

    void TakeSnapshot()
    {
        std::optional<Snapshot> taken;
        {
            std::scoped_lock lock(snapshot_mutex_);
            taken.swap(snapshot_);
        }
        if (!taken) return;
        Snapshot& s = *taken;
        // Exploration caches are rebuilt only when what they depend on changed.
        const bool carto_changed = s.bits.words != bits_.words || s.bits.width != bits_.width || s.bits.height != bits_.height ||
                                   s.continent != carto_continent_ || s.birds_eye != birds_eye_;
        bits_ = std::move(s.bits);
        carto_continent_ = s.continent;
        birds_eye_ = s.birds_eye;
        here_map_ = s.map_id;
        here_explorable_ = s.explorable;
        character_ = s.character;
        if (carto_changed) ++serial_;
        if (character_.empty()) return;
        SwitchOptionsTo(character_);

        bool changed = false;
        // Quest givers: "!" NPCs are remembered, the same NPC seen without one is forgotten.
        auto& givers = settings_.quest_givers;
        for (const auto& n : s.npcs) {
            if (n.boss) continue;
            auto same = [&](const RecordedGiver& g) {
                return g.map_id == s.map_id && g.npc_id == n.npc_id && g.character == character_ && std::abs(g.x - n.x) < kSameNpcDistance &&
                       std::abs(g.y - n.y) < kSameNpcDistance;
            };
            const auto it = std::ranges::find_if(givers, same);
            if (!n.quest) {
                // Generic NPCs (guards) share an id: only forget it if no "!" NPC of the kind is still there.
                const bool twin = it != givers.end() && std::ranges::any_of(s.npcs, [&](const LiveNpc& o) {
                    return o.quest && o.npc_id == it->npc_id && std::abs(o.x - it->x) < kSameNpcDistance && std::abs(o.y - it->y) < kSameNpcDistance;
                });
                if (it != givers.end() && !twin) {
                    givers.erase(it);
                    changed = true;
                }
                continue;
            }
            const auto& name = game_text::AgentName(n.agent_id);
            const auto& english = game_text::AgentName(n.agent_id, game_text::kEnglish);
            if (it == givers.end()) {
                givers.push_back({character_, s.map_id, n.npc_id, n.x, n.y, name, english});
                changed = true;
            }
            else {
                if (it->name != name && !name.empty()) {
                    it->name = name;
                    changed = true;
                }
                if (it->english != english && !english.empty()) {
                    it->english = english;
                    changed = true;
                }
                if (std::abs(it->x - n.x) > 200 || std::abs(it->y - n.y) > 200) {
                    it->x = n.x;
                    it->y = n.y;
                }
            }
        }
        // Quest objectives: where the marker sits in its area; dropped with the quest.
        auto& objectives = settings_.quest_objectives;
        for (const auto& o : s.objectives) {
            const auto it = std::ranges::find_if(objectives, [&](const RecordedObjective& r) {
                return r.quest_id == o.quest_id && r.map_id == s.map_id && r.character == character_;
            });
            if (it == objectives.end()) {
                objectives.push_back({character_, o.quest_id, s.map_id, o.x, o.y});
                changed = true;
            }
            else if (std::abs(it->x - o.x) > 1 || std::abs(it->y - o.y) > 1) {
                it->x = o.x;
                it->y = o.y;
                changed = true;
            }
        }
        if (s.quest_log && !s.quest_ids.empty()) {
            const auto removed = std::erase_if(objectives, [&](const RecordedObjective& r) {
                return r.character == character_ && std::ranges::find(s.quest_ids, r.quest_id) == s.quest_ids.end();
            });
            changed |= removed != 0;
        }
        changed |= RecordTraders(s);
        changed |= RecordCollectors(s);
        changed |= RecordPreGivers(s);
        changed |= RecordPreSpawns(s);
        changed |= TrackPreQuests(s);
        changed |= RecordChests(s);
        // Bosses with an elite or a green item: where they were first seen.
        const auto& greens = Greens();
        for (const auto& n : s.npcs) {
            if (!n.boss) continue;
            const auto& name = game_text::AgentName(n.agent_id, game_text::kEnglish);
            if (name.empty() || !greens.interesting_bosses.contains(name)) continue;
            const bool known = std::ranges::any_of(settings_.bosses, [&](const RecordedBoss& b) { return b.map_id == s.map_id && b.name == name; });
            if (known) continue;
            settings_.bosses.push_back({name, s.map_id, n.x, n.y});
            changed = true;
        }
        if (changed) RequestSave();
    }

    // --- Areas: names, locked areas, travel, exploration labels -----------------------------------

    void DrawAreas(ImDrawList* d)
    {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        ImFont* font = sdk::Host().font_bold;
        const float font_size = ctx_->zoom >= 1.0f ? 14.0f : 11.0f;
        const bool progress = settings_.show_progress && HasCarto();
        uint32_t clicked_map = 0;
        for (uint32_t id = 1; id < static_cast<uint32_t>(MapID::Count); ++id) {
            const auto* info = GW::Map::GetMapInfo(static_cast<MapID>(id));
            if (!info || static_cast<int>(info->continent) != continent_ || !info->name_id || !info->GetIsOnWorldMap() || info->GetIsPvP()) continue;
            const bool outpost = IsOutpost(info);
            const bool unlocked = GW::Map::GetIsMapUnlocked(static_cast<MapID>(id));
            if (settings_.highlight_locked && !unlocked && info->type == GW::RegionType::ExplorableZone) {
                ImVec2 bmin, bmax;
                if (mg::WorldMapBounds(id, &bmin, &bmax)) d->AddRectFilled(ToScreen(bmin.x, bmin.y), ToScreen(bmax.x, bmax.y), settings_.locked_color);
            }
            if (!info->x && !info->y) continue;
            const ImVec2 s = ToScreen(static_cast<float>(info->x), static_cast<float>(info->y));
            float label_y = s.y + 10;
            const bool named = outpost ? settings_.show_outpost_names : settings_.show_explorable_names && info->type == GW::RegionType::ExplorableZone;
            if (named) {
                const auto& name = game_text::MapName(id);
                if (!name.empty() && name != " ") {
                    const ImVec2 ts = TextSize(font, font_size, name.c_str());
                    const ImVec2 pos(s.x - ts.x / 2, label_y);
                    label_y += ts.y;
                    const ImU32 col = !unlocked ? IM_COL32(200, 120, 120, 230) : outpost ? IM_COL32(255, 235, 170, 255) : IM_COL32(220, 220, 220, 220);
                    OutlinedText(d, font, font_size, pos, col, name.c_str());
                    const bool over = mouse_on_map_ && mouse.x >= pos.x && mouse.x <= pos.x + ts.x && mouse.y >= pos.y && mouse.y <= pos.y + ts.y;
                    if (over && outpost && unlocked && settings_.ctrl_click_travel) {
                        d->AddRect(ImVec2(pos.x - 2, pos.y - 1), ImVec2(pos.x + ts.x + 2, pos.y + ts.y + 1), ui::color::Accent, 3.0f);
                        tooltip_ = "Ctrl+click to travel to " + name;
                        if (ImGui::GetIO().KeyCtrl && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) clicked_map = id;
                    }
                }
            }
            if (progress && info->type == GW::RegionType::ExplorableZone && continent_ == carto_continent_) DrawAreaProgress(d, id, ImVec2(s.x, label_y));
        }
        if (clicked_map) {
            GW::GameThread::Enqueue([clicked_map] { GW::Map::Travel(static_cast<MapID>(clicked_map)); });
            sdk::Toast(sdk::LogLevel::Info, TR("Travelling to ") + game_text::MapName(clicked_map));
        }
    }

    // --- Exploration ------------------------------------------------------------------------------

    // The game's explored squares are for the continent you are on; baked data must exist for it.
    [[nodiscard]] bool HasCarto() const { return !bits_.Empty() && carto_continent_ >= 0 && carto::Baked(carto_continent_); }

    struct AreaCells {
        bool ready = false;
        std::vector<carto::Cell> cells;  // creditable squares the area's ground uncovers
        uint64_t serial = ~0ull;
        carto::Progress progress;
    };

    // The squares an area can uncover: every square its walkable ground (from Gw.dat) touches and
    // the ring around it, as far as they can be credited at all.
    AreaCells& Area(uint32_t map_id)
    {
        AreaCells& a = area_cells_[map_id];
        if (!a.ready) {
            const auto file = map_files::Get(map_id);
            ImVec2 o;
            if (!file || !Origin(map_id, &o)) return a;
            std::set<carto::Cell> ground;
            for (const auto& b : file->fine.walkable) {
                const ImVec2 w0 = GameToWorld(o, b.x0, b.y1), w1 = GameToWorld(o, b.x1, b.y0);
                const int cx0 = static_cast<int>(std::floor(w0.x / carto::kUnitsPerCell)), cx1 = static_cast<int>(std::floor(w1.x / carto::kUnitsPerCell));
                const int cy0 = static_cast<int>(std::floor(w0.y / carto::kUnitsPerCell)), cy1 = static_cast<int>(std::floor(w1.y / carto::kUnitsPerCell));
                if (static_cast<int64_t>(cx1 - cx0 + 1) * (cy1 - cy0 + 1) > 4096) continue;
                for (int cy = cy0; cy <= cy1; ++cy) {
                    for (int cx = cx0; cx <= cx1; ++cx) ground.insert({cx, cy});
                }
            }
            const auto* info = GW::Map::GetMapInfo(static_cast<MapID>(map_id));
            const int continent = info ? static_cast<int>(info->continent) : -1;
            std::set<carto::Cell> credit;
            for (const auto& c : ground) {
                for (int dy = -carto::kRevealRadius; dy <= carto::kRevealRadius; ++dy) {
                    for (int dx = -carto::kRevealRadius; dx <= carto::kRevealRadius; ++dx) {
                        if (carto::Creditable(continent, c.x + dx, c.y + dy)) credit.insert({c.x + dx, c.y + dy});
                    }
                }
            }
            a.cells.assign(credit.begin(), credit.end());
            a.ready = true;
        }
        if (a.serial != serial_) {
            a.serial = serial_;
            a.progress = {};
            for (const auto& c : a.cells) {
                ++a.progress.total;
                if (bits_.Explored(c.x, c.y)) ++a.progress.explored;
            }
        }
        return a;
    }

    void DrawAreaProgress(ImDrawList* d, uint32_t map_id, ImVec2 at)
    {
        const AreaCells& a = Area(map_id);
        if (!a.ready || a.progress.total == 0) return;
        const float f = a.progress.Fraction();
        const std::string label = a.progress.explored == a.progress.total ? "100%" : std::format("{:.0f}%", std::floor(f * 100.0f));
        ImFont* font = sdk::Host().font_bold;
        const float size = 11.0f;
        const ImVec2 ts = TextSize(font, size, label.c_str());
        const ImVec2 pos(at.x - ts.x / 2, at.y + 1);
        const ImU32 col = f >= 1.0f ? ui::color::Success : ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 0.35f + 0.6f * f, 0.35f, 1.0f));
        d->AddRectFilled(ImVec2(pos.x - 3, pos.y - 1), ImVec2(pos.x + ts.x + 3, pos.y + ts.y + 1), IM_COL32(0, 0, 0, 150), 3.0f);
        d->AddText(font, size, pos, col, label.c_str());
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        if (mouse_on_map_ && mouse.x >= pos.x - 3 && mouse.x <= pos.x + ts.x + 3 && mouse.y >= pos.y - 1 && mouse.y <= pos.y + ts.y + 1) {
            tooltip_ = std::format("{}\nExplored {} of {} squares this area can uncover ({:.1f}%)", game_text::MapName(map_id), a.progress.explored,
                                   a.progress.total, f * 100.0f);
        }
    }

    // Unexplored squares and the continent's progress, again whenever the explored squares change.
    void RefreshCarto()
    {
        if (!HasCarto() || fog_serial_ == serial_) return;
        fog_serial_ = serial_;
        constexpr carto::Rect all{INT_MIN / 4, INT_MIN / 4, INT_MAX / 4, INT_MAX / 4};
        fog_[0] = carto::FogRuns(bits_, carto_continent_, all, carto::Fog::Coverable);
        fog_[1] = carto::FogRuns(bits_, carto_continent_, all, carto::Fog::GlitchOnly);
        fog_[2] = carto::FogRuns(bits_, carto_continent_, all, carto::Fog::Uncoverable);
        carto::Rect extent;
        carto::Baked(carto_continent_, &extent);
        continent_progress_ = carto::Count(bits_, carto_continent_, extent);
    }

    void DrawFog(ImDrawList* d)
    {
        if (!HasCarto() || carto_continent_ != continent_) return;
        const bool show[3] = {settings_.show_fog, settings_.show_glitch_only, settings_.show_uncoverable};
        const ImU32 colors[3] = {settings_.fog_color, kGlitchOnlyColor, kUncoverableColor};
        const float cell = carto::kUnitsPerCell;
        for (int k = 0; k < 3; ++k) {
            if (!show[k]) continue;
            for (const auto& r : fog_[k]) {
                const float x0 = r.x0 * cell, x1 = r.x1 * cell, y0 = r.y * cell, y1 = (r.y + 1) * cell;
                if (!InView(x0, y0, x1, y1)) continue;
                d->AddRectFilled(ToScreen(x0, y0), ToScreen(x1, y1), colors[k]);
            }
        }
    }

    // Squares of your current map's walkable ground that would still uncover something.
    void DrawStandSquares(ImDrawList* d)
    {
        if (!HasCarto() || !here_explorable_ || carto_continent_ != continent_ || here_map_ != static_cast<uint32_t>(GW::Map::GetMapID())) return;
        ImVec2 origin;
        if (!mg::GamePosToWorldMap(0, 0, &origin)) return;
        if (stand_map_ != here_map_) {
            const auto& traps = mg::PathingMap();
            if (traps.empty()) return;
            stand_traps_.clear();
            for (const auto& t : traps) stand_traps_.push_back({t.xtl, t.xtr, t.yt, t.xbl, t.xbr, t.yb});
            stand_cells_ = carto::StandableCells(stand_traps_, origin.x, origin.y);
            stand_map_ = here_map_;
            stand_serial_ = ~0ull;
            stand_path_.clear();
            stand_target_ = {INT_MIN, INT_MIN};
        }
        const int radius = birds_eye_ ? carto::kRevealRadiusBirdsEye : carto::kRevealRadius;
        if (stand_serial_ != serial_) {
            stand_serial_ = serial_;
            stand_reveals_.resize(stand_cells_.size());
            for (size_t i = 0; i < stand_cells_.size(); ++i) stand_reveals_[i] = carto::Reveals(bits_, carto_continent_, stand_cells_[i].x, stand_cells_[i].y, radius);
        }
        const auto* me = GW::Agents::GetControlledCharacter();
        if (!me) return;
        const ImVec2 me_world = GameToWorld(origin, me->pos.x, me->pos.y);
        const carto::Cell from = carto::CellAt(me_world.x, me_world.y);
        const float cell = carto::kUnitsPerCell;
        const int max_reveals = (2 * radius + 1) * (2 * radius + 1);
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        for (size_t i = 0; i < stand_cells_.size(); ++i) {
            if (stand_reveals_[i] <= 0) continue;
            const auto& c = stand_cells_[i];
            const ImVec2 a = ToScreen(c.x * cell, c.y * cell), b = ToScreen((c.x + 1) * cell, (c.y + 1) * cell);
            const float t = static_cast<float>(stand_reveals_[i]) / static_cast<float>(max_reveals);
            d->AddRectFilled(a, b, WithAlpha(kStandColor, static_cast<int>(25 + 70 * t)));
            d->AddRect(a, b, WithAlpha(kStandColor, static_cast<int>(90 + 120 * t)), 0.0f, 1.0f);
            if (mouse_on_map_ && mouse.x >= a.x && mouse.x < b.x && mouse.y >= a.y && mouse.y < b.y) {
                tooltip_ = std::format("Standing here uncovers {} more square{}", stand_reveals_[i], stand_reveals_[i] == 1 ? "" : "s");
            }
        }
        const int best = carto::BestStandCell(stand_cells_, stand_reveals_, from);
        if (best < 0) {
            stand_path_.clear();
            return;
        }
        const auto& target = stand_cells_[static_cast<size_t>(best)];
        const ImVec2 a = ToScreen(target.x * cell, target.y * cell), b = ToScreen((target.x + 1) * cell, (target.y + 1) * cell);
        d->AddRect(a, b, WithAlpha(kTargetColor, static_cast<int>(150 + 105 * Pulse())), 0.0f, 3.0f);
        if (!settings_.show_stand_route) return;
        UpdateStandPath(target, origin, me);
        std::vector<ImVec2> pts;
        if (!stand_path_.empty()) {
            for (const auto& p : stand_path_) pts.push_back(ToScreen(GameToWorld(origin, p.x, p.y)));
        }
        else {
            pts = {ToScreen(me_world), ImVec2((a.x + b.x) / 2, (a.y + b.y) / 2)};
        }
        mg::DashedPolyline(d, pts, kTargetColor, 2.0f);
    }

    // Walking path to the best square, searched on a worker whenever the target changes or you
    // have walked on.
    void UpdateStandPath(carto::Cell target, ImVec2 origin, const GW::AgentLiving* me)
    {
        if (stand_search_.valid() && stand_search_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            const auto path = stand_search_.get();
            if (path.status == pathing::Status::Ok && stand_search_map_ == stand_map_) stand_path_ = path.points;
            else stand_path_.clear();
        }
        if (stand_search_.valid()) return;
        const auto graph = quest_route::CurrentGraph();
        if (!graph) return;
        const auto now = Clock::now();
        const pathing::Vec2 from{me->pos.x, me->pos.y};
        const float moved = std::hypot(from.x - stand_from_.x, from.y - stand_from_.y);
        if (target == stand_target_ && (moved < 400.0f || now - stand_search_at_ < std::chrono::seconds(1))) return;
        if (target != stand_target_) stand_path_.clear();
        // Aim at the ground inside the square: its middle, moved into the first trapezoid touching it.
        const float cell = carto::kUnitsPerCell;
        const float gx0 = (target.x * cell - origin.x) * kGwinchesPerUnit, gx1 = ((target.x + 1) * cell - origin.x) * kGwinchesPerUnit;
        const float gy0 = -((target.y + 1) * cell - origin.y) * kGwinchesPerUnit, gy1 = -(target.y * cell - origin.y) * kGwinchesPerUnit;
        pathing::Vec2 goal{(gx0 + gx1) / 2, (gy0 + gy1) / 2};
        for (const auto& t : stand_traps_) {
            if (!terrain::Touches(t, gx0, gy0, gx1, gy1)) continue;
            const float tx0 = std::max(gx0, std::min(t.xtl, t.xbl)), tx1 = std::min(gx1, std::max(t.xtr, t.xbr));
            const float ty0 = std::max(gy0, std::min(t.yt, t.yb)), ty1 = std::min(gy1, std::max(t.yt, t.yb));
            goal = {(tx0 + tx1) / 2, (ty0 + ty1) / 2};
            break;
        }
        stand_target_ = target;
        stand_search_map_ = stand_map_;
        stand_from_ = from;
        stand_search_at_ = now;
        stand_search_ = std::async(std::launch::async, [graph, from, goal, layer = me->pos.zplane, blocked = quest_route::BlockedLayers()] {
            return graph->Search(from, layer, goal, blocked);
        });
    }

    // --- Walkable ground from Gw.dat --------------------------------------------------------------

    void DrawPaths(ImDrawList* d)
    {
        const float ppu = PixelsPerUnit();
        const bool fine = ppu >= 1.0f;
        for (uint32_t id = 1; id < static_cast<uint32_t>(MapID::Count); ++id) {
            const auto* info = GW::Map::GetMapInfo(static_cast<MapID>(id));
            if (!info || static_cast<int>(info->continent) != continent_ || !info->GetIsOnWorldMap() || info->GetIsPvP()) continue;
            const bool mission = IsMission(info);
            if (!(mission ? settings_.show_mission_paths : settings_.show_area_paths && IsArea(info))) continue;
            ImVec2 bmin, bmax;
            if (!mg::WorldMapBounds(id, &bmin, &bmax) || !InView(bmin.x, bmin.y, bmax.x, bmax.y)) continue;
            const auto file = map_files::Get(id);
            ImVec2 o;
            if (!file || !Origin(id, &o)) continue;
            const auto& grid = fine ? file->fine : file->coarse;
            const ImU32 col = mission ? settings_.path_color : settings_.area_path_color;
            for (const auto& b : grid.walkable) {
                const ImVec2 w0 = GameToWorld(o, b.x0, b.y1), w1 = GameToWorld(o, b.x1, b.y0);
                if (!InView(w0.x, w0.y, w1.x, w1.y)) continue;
                d->AddRectFilled(ToScreen(w0), ToScreen(w1), col);
            }
            if (!fine || ppu < 1.5f) continue;
            const ImU32 edge = WithAlpha(col, std::min(255, static_cast<int>((col >> IM_COL32_A_SHIFT) & 0xFF) * 3));
            for (const auto& b : grid.edges) {
                const ImVec2 w0 = GameToWorld(o, b.x0, b.y1), w1 = GameToWorld(o, b.x1, b.y0);
                if (!InView(w0.x, w0.y, w1.x, w1.y)) continue;
                d->AddLine(ToScreen(w0), ToScreen(w1), edge, 1.0f);
            }
        }
    }

    // --- Portals and Mission Map routes -----------------------------------------------------------

    [[nodiscard]] const KnownMap* FindKnown(uint32_t map_id) const
    {
        const auto it = std::ranges::find(settings_.known_maps, map_id, &KnownMap::map_id);
        return it == settings_.known_maps.end() ? nullptr : &*it;
    }

    void RebuildPortalMarkers()
    {
        portals_dirty_ = false;
        portal_markers_.clear();
        const auto& maps = settings_.known_maps;
        for (size_t a = 0; a < maps.size(); ++a) {
            for (const auto& p : maps[a].portals) {
                PortalMarker m{ImVec2(p.x, p.y), maps[a].map_id, 0};
                bool drawn_by_other = false;
                for (size_t b = 0; b < maps.size() && !m.map_b; ++b) {
                    if (maps[b].map_id == m.map_a) continue;
                    for (const auto& q : maps[b].portals) {
                        if (std::abs(q.x - p.x) > kPortalLinkDistance || std::abs(q.y - p.y) > kPortalLinkDistance) continue;
                        m.map_b = maps[b].map_id;
                        drawn_by_other = b < a;
                        break;
                    }
                }
                if (!drawn_by_other) portal_markers_.push_back(m);
            }
        }
    }

    void DrawPortals(ImDrawList* d)
    {
        if (portals_dirty_) RebuildPortalMarkers();
        const float r = std::lerp(4.0f, 7.0f, std::clamp(ctx_->zoom, 0.0f, 1.0f));
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        for (const auto& m : portal_markers_) {
            if (!OnContinent(m.map_a)) continue;
            const ImVec2 s = ToScreen(m.world.x, m.world.y);
            if (!Inside(s)) continue;
            const bool linked = m.map_b != 0;
            d->AddCircleFilled(s, r + 1.5f, IM_COL32(0, 0, 0, 200));
            d->AddCircleFilled(s, r, linked ? IM_COL32(90, 170, 255, 235) : IM_COL32(150, 150, 150, 200));
            d->AddCircle(s, r * 0.55f, IM_COL32(230, 245, 255, linked ? 230 : 150), 0, 1.5f);
            if (!mouse_on_map_ || !Near(mouse, s, r + 2)) continue;
            const auto& a = game_text::MapName(m.map_a);
            tooltip_ = linked ? std::format("Portal\n{} <-> {}", a, game_text::MapName(m.map_b))
                              : std::format("Portal from {}\nThe area behind it has not been entered yet.", a);
        }
    }

    void DrawRoutes(ImDrawList* d)
    {
        const auto* routes = mission_routes::g_published;
        if (!routes) return;
        const float th = settings_.route_thickness;
        std::vector<ImVec2> pts;
        for (const auto& r : *routes) {
            if (!r.visible || r.points.empty() || !OnContinent(r.map_id)) continue;
            ImVec2 origin;
            if (!Origin(r.map_id, &origin)) continue;
            pts.clear();
            for (const auto& p : r.points) pts.push_back(ToScreen(GameToWorld(origin, p.x, p.y)));
            if (pts.size() > 1) {
                d->AddPolyline(pts.data(), static_cast<int>(pts.size()), IM_COL32(0, 0, 0, 160), th + 2.0f);
                d->AddPolyline(pts.data(), static_cast<int>(pts.size()), r.color, th);
            }
            for (const ImVec2& p : pts) d->AddCircleFilled(p, th + 1.0f, r.color);
            if (!r.name.empty() && ctx_->zoom >= 1.0f) {
                d->AddText(ImVec2(pts[0].x + th + 5, pts[0].y - 6), IM_COL32(0, 0, 0, 220), r.name.c_str());
                d->AddText(ImVec2(pts[0].x + th + 4, pts[0].y - 7), r.color | IM_COL32_A_MASK, r.name.c_str());
            }
        }
    }

    // The player's own markers and lines from the Minimap. Those set for every map (map id 0)
    // belong to the map you are in.
    void DrawMinimapCustom(ImDrawList* d)
    {
        const auto current = static_cast<uint32_t>(GW::Map::GetMapID());
        const auto place = [&](uint32_t map_id, ImVec2* origin) {
            if (!map_id) map_id = current;
            return map_id && OnContinent(map_id) && Origin(map_id, origin);
        };
        if (const auto* lines = minimap_custom::g_lines) {
            for (const auto& l : *lines) {
                ImVec2 origin;
                if (!l.visible || !place(l.map_id, &origin)) continue;
                const ImVec2 a = ToScreen(GameToWorld(origin, l.x1, l.y1));
                const ImVec2 b = ToScreen(GameToWorld(origin, l.x2, l.y2));
                if (std::max(a.x, b.x) < min_.x || std::min(a.x, b.x) > max_.x || std::max(a.y, b.y) < min_.y || std::min(a.y, b.y) > max_.y) continue;
                d->AddLine(a, b, l.color, std::max(1.0f, l.thickness * 0.75f));
            }
        }
        if (const auto* markers = minimap_custom::g_markers) {
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            for (const auto& m : *markers) {
                ImVec2 origin;
                if (!m.visible || !place(m.map_id, &origin)) continue;
                const ImVec2 w = GameToWorld(origin, m.x, m.y);
                const ImVec2 s = ToScreen(w);
                const ImVec2 e = ToScreen(ImVec2(w.x + m.size / kGwinchesPerUnit, w.y));
                const float r = std::max(3.0f, e.x - s.x);
                if (m.filled) d->AddCircleFilled(s, r, m.color, 32);
                else d->AddCircle(s, r, m.color, 32, 2.0f);
                if (!m.name.empty() && mouse_on_map_ && Near(mouse, s, r + 2)) tooltip_ = m.name;
            }
        }
    }

    // In an outpost: the party's hard mode, as on the party window.
    static void HardModeCheckbox()
    {
        if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Outpost) return;
        bool hard = GW::PartyMgr::GetIsPartyInHardMode();
        if (ui::CheckboxHelp(TR("Hard mode"), &hard, TR("Switches the party between normal and hard mode, like the switch on the party window. "
                                                 "Only in an outpost, only as party leader, and only once hard mode is unlocked."))) {
            GW::GameThread::Enqueue([hard] { GW::PartyMgr::SetHardMode(hard); });
        }
    }

    bool QuestColorEditors()
    {
        auto& s = settings_;
        bool c = ui::CheckboxHelp(TR("Own quest marker colours"), &s.custom_quest_colors,
                                  TR("Colours the quest stars on the world map: one colour for the active quest, one for all others."));
        if (!s.custom_quest_colors) return c;
        ImGui::Indent();
        c |= ui::ColorEdit(TR("Active quest"), &s.active_quest_color);
        c |= ui::ColorEdit(TR("Other quests"), &s.other_quest_color);
        ImGui::Unindent();
        return c;
    }

    void DrawPlayer(ImDrawList* d)
    {
        const auto* me = GW::Agents::GetControlledCharacter();
        const auto* here = GW::Map::GetMapInfo();
        ImVec2 w;
        if (!me || !here || static_cast<int>(here->continent) != continent_ || !mg::GamePosToWorldMap(me->pos.x, me->pos.y, &w)) return;
        const ImVec2 s = ToScreen(w.x, w.y);
        const float a = -me->rotation_angle;
        const ImVec2 tip(s.x + std::cos(a) * 6, s.y + std::sin(a) * 6);
        const ImVec2 l(s.x + std::cos(a + 2.5f) * 4, s.y + std::sin(a + 2.5f) * 4);
        const ImVec2 r(s.x + std::cos(a - 2.5f) * 4, s.y + std::sin(a - 2.5f) * 4);
        d->AddTriangleFilled(tip, l, r, IM_COL32(0, 0, 0, 200));
        d->AddTriangleFilled(ImVec2(s.x + (tip.x - s.x) * 0.85f, s.y + (tip.y - s.y) * 0.85f),
                             ImVec2(s.x + (l.x - s.x) * 0.7f, s.y + (l.y - s.y) * 0.7f),
                             ImVec2(s.x + (r.x - s.x) * 0.7f, s.y + (r.y - s.y) * 0.7f), IM_COL32_WHITE);
    }

    // --- Quests -----------------------------------------------------------------------------------

    [[nodiscard]] const RecordedObjective* FindObjective(uint32_t quest_id, uint32_t map_id) const
    {
        for (const auto& o : settings_.quest_objectives) {
            if (o.quest_id == quest_id && o.map_id == map_id && o.character == character_) return &o;
        }
        return nullptr;
    }

    void DrawQuests(ImDrawList* d)
    {
        GW::QuestLog* log = GW::QuestMgr::GetQuestLog();
        if (!log || !log->valid()) return;
        const auto active = GW::QuestMgr::GetActiveQuestId();
        const float rotation = static_cast<float>(ImGui::GetTime()) * 0.6f;
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const auto current_map = GW::Map::GetMapID();
        const auto* here = GW::Map::GetMapInfo();
        const bool here_on_continent = here && static_cast<int>(here->continent) == continent_;
        GW::Constants::QuestID clicked{};
        bool any_clicked = false;

        // The walking path to the active quest on this map.
        if (settings_.show_quest_route && here_on_continent) {
            const auto& route = quest_route::Get();
            ImVec2 origin;
            if (route.state == quest_route::State::Ready && route.points.size() > 1 && mg::GamePosToWorldMap(0, 0, &origin)) {
                std::vector<ImVec2> pts;
                for (const auto& p : route.points) pts.push_back(ToScreen(GameToWorld(origin, p.x, p.y)));
                mg::DashedPolyline(d, pts, kQuestRouteColor, 2.5f);
            }
        }

        for (GW::Quest& q : *log) {
            if (q.IsCompleted() && q.map_to == MapID::None) continue;
            const auto* to = GW::Map::GetMapInfo(q.map_to);
            if (!to) continue;
            const bool is_active = q.quest_id == active;
            const bool marker = std::isfinite(q.marker.x) && std::isfinite(q.marker.y) && (q.marker.x != 0 || q.marker.y != 0);
            // Where the objective is: exact on this map, as last seen elsewhere, else the target area.
            ImVec2 world{};
            bool exact = false;
            ImVec2 w;
            if (q.map_to == current_map && marker && mg::GamePosToWorldMap(q.marker.x, q.marker.y, &w)) {
                world = w;
                exact = true;
            }
            else if (const auto* rec = FindObjective(static_cast<uint32_t>(q.quest_id), static_cast<uint32_t>(q.map_to)); rec && Origin(rec->map_id, &w)) {
                world = GameToWorld(w, rec->x, rec->y);
                exact = true;
            }
            else {
                world = MarkerPoint(to);
            }
            const bool on_continent = static_cast<int>(to->continent) == continent_ && (world.x != 0 || world.y != 0);
            // Objectives in another area point at the exit on this map: link the two for the active quest.
            if (is_active && q.map_to != current_map && marker && here_on_continent && mg::GamePosToWorldMap(q.marker.x, q.marker.y, &w)) {
                const ImVec2 exit = ToScreen(w);
                d->AddCircleFilled(exit, 2.5f, IM_COL32(255, 210, 60, 230));
                if (on_continent) {
                    const ImVec2 line[2] = {exit, ToScreen(world)};
                    mg::DashedPolyline(d, line, IM_COL32(255, 210, 60, 160), 1.5f);
                }
            }
            if (!on_continent) continue;
            const ImVec2 s = ToScreen(world);
            const float r = is_active ? 11.0f : 8.0f;
            ImU32 fill = is_active ? IM_COL32(255, 210, 60, 255) : IM_COL32(255, 255, 255, exact ? 170 : 110);
            if (settings_.custom_quest_colors) {
                fill = is_active ? settings_.active_quest_color : settings_.other_quest_color;
                // Not yet located: fainter, as without own colours.
                if (!exact && !is_active) fill = (fill & ~IM_COL32_A_MASK) | ((((fill >> IM_COL32_A_SHIFT) & 0xFF) * 2 / 3) << IM_COL32_A_SHIFT);
            }
            Star(d, s, r, rotation, fill, IM_COL32(40, 30, 0, 220));
            if (!mouse_on_map_ || !Near(mouse, s, r * 1.2f)) continue;
            const auto& name = q.name ? game_text::Decode(q.name) : std::string{};
            tooltip_ = std::format("{}{}\n{}{}{}", is_active ? "[Active] " : "", name.empty() ? "Quest" : name, game_text::MapName(static_cast<uint32_t>(q.map_to)),
                                   exact ? "" : "\nSomewhere in this area: its exact spot shows once you have been there with the quest.",
                                   is_active ? "" : "\nClick to make it your active quest");
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !is_active) {
                clicked = q.quest_id;
                any_clicked = true;
            }
        }
        if (any_clicked) GW::GameThread::Enqueue([clicked] { GW::QuestMgr::SetActiveQuestId(clicked); });
    }

    void DrawQuestGivers(ImDrawList* d)
    {
        if (character_.empty()) return;
        ImFont* font = sdk::Host().font_bold;
        const float r = std::lerp(6.0f, 8.0f, std::clamp(ctx_->zoom, 0.0f, 1.0f));
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const ImVec2 bang = TextSize(font, r * 1.8f, "!");
        for (const auto& g : settings_.quest_givers) {
            if (g.character != character_ || !OnContinent(g.map_id)) continue;
            ImVec2 o;
            if (!Origin(g.map_id, &o)) continue;
            const ImVec2 s = ToScreen(GameToWorld(o, g.x, g.y));
            if (!Inside(s)) continue;
            d->AddCircleFilled(s, r + 1.5f, IM_COL32(0, 0, 0, 200));
            d->AddCircleFilled(s, r, kGiverColor);
            d->AddText(font, r * 1.8f, ImVec2(s.x - bang.x / 2, s.y - bang.y / 2), IM_COL32(255, 255, 255, 255), "!");
            if (!mouse_on_map_ || !Near(mouse, s, r + 2)) continue;
            const std::string& page = g.english.empty() ? g.name : g.english;
            tooltip_ = std::format("Quest giver{}{}\n{}\nHad a quest to offer when you were last there.{}", g.name.empty() ? "" : ": ", g.name,
                                   game_text::MapName(g.map_id), page.empty() ? "" : "\nRight-click: wiki link");
            if (!page.empty()) hovered_giver_ = WikiMenu{g.name.empty() ? page : g.name, g.map_id, {}, {}, page};
        }
    }

    // --- Traders ----------------------------------------------------------------------------------

    bool TraderKindFilter(uint32_t* mask)
    {
        bool c = false;
        for (uint32_t k = 1; k < static_cast<uint32_t>(traders::Kind::Count); ++k) {
            if (k > 1 && k != 6) ImGui::SameLine();
            bool on = (*mask >> k) & 1;
            ImGui::PushStyleColor(ImGuiCol_CheckMark, traders::KindColor(static_cast<traders::Kind>(k)));
            if (ImGui::Checkbox(std::format("{}##trader{}", traders::KindName(static_cast<traders::Kind>(k)), k).c_str(), &on)) {
                *mask ^= 1u << k;
                c = true;
            }
            ImGui::PopStyleColor();
        }
        return c;
    }

    // Friendly NPCs whose name says they trade: remembered where seen, moved when seen elsewhere nearby.
    bool RecordTraders(const Snapshot& s)
    {
        bool changed = false;
        for (const auto& n : s.npcs) {
            if (n.boss) continue;
            const auto& english = game_text::AgentName(n.agent_id, game_text::kEnglish);
            const auto kind = traders::Classify(english);
            if (kind == traders::Kind::None) continue;
            const auto& name = game_text::AgentName(n.agent_id);
            const auto k = static_cast<uint32_t>(kind);
            const auto it = std::ranges::find_if(settings_.traders, [&](const RecordedTrader& t) {
                return t.map_id == s.map_id && t.kind == k && t.npc_id == n.npc_id && std::abs(t.x - n.x) < kSameNpcDistance && std::abs(t.y - n.y) < kSameNpcDistance;
            });
            if (it == settings_.traders.end()) {
                settings_.traders.push_back({s.map_id, n.npc_id, k, n.x, n.y, name.empty() ? english : name});
                changed = true;
            }
            else if (!name.empty() && it->name != name) {
                it->name = name;
                changed = true;
            }
            else if (std::abs(it->x - n.x) > 200 || std::abs(it->y - n.y) > 200) {
                it->x = n.x;
                it->y = n.y;
                changed = true;
            }
        }
        return changed;
    }

    [[nodiscard]] bool TraderShown(const RecordedTrader& t) const
    {
        return t.kind > 0 && t.kind < static_cast<uint32_t>(traders::Kind::Count) && ((settings_.trader_kinds >> t.kind) & 1) && OnContinent(t.map_id);
    }

    static std::string TraderLine(const RecordedTrader& t)
    {
        const char* kind = traders::KindName(static_cast<traders::Kind>(t.kind));
        return t.name.empty() || t.name == kind ? std::string(kind) : std::format("{}: {}", kind, t.name);
    }

    // Zoomed out: one coin per area with the number of traders; zoomed in: a badge per trader.
    void DrawTraders(ImDrawList* d)
    {
        ImFont* font = sdk::Host().font_bold;
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const bool grouped = ctx_->zoom < 1.0f;
        std::map<uint32_t, std::vector<const RecordedTrader*>> by_map;
        for (const auto& t : settings_.traders) {
            if (TraderShown(t)) by_map[t.map_id].push_back(&t);
        }
        for (auto& [map_id, list] : by_map) {
            ImVec2 o;
            if (!Origin(map_id, &o)) continue;
            std::ranges::sort(list, {}, &RecordedTrader::kind);
            if (grouped) {
                float gx = 0, gy = 0;
                for (const auto* t : list) {
                    gx += t->x;
                    gy += t->y;
                }
                const ImVec2 s = ToScreen(GameToWorld(o, gx / list.size(), gy / list.size()));
                if (!Inside(s)) continue;
                const float r = 6.0f;
                const std::string count = std::to_string(list.size());
                const ImVec2 ts = TextSize(font, 10.0f, count.c_str());
                d->AddCircleFilled(s, r + 1.5f, IM_COL32(0, 0, 0, 210));
                d->AddCircleFilled(s, r, traders::KindColor(traders::Kind::Merchant));
                d->AddCircle(s, r - 2.0f, IM_COL32(120, 80, 10, 255), 0, 1.0f);
                d->AddText(font, 10.0f, ImVec2(s.x - ts.x / 2, s.y - ts.y / 2), IM_COL32(40, 25, 0, 255), count.c_str());
                if (!mouse_on_map_ || !Near(mouse, s, r + 3)) continue;
                std::string text = "Traders in " + game_text::MapName(map_id);
                for (const auto* t : list) text += "\n  " + TraderLine(*t);
                tooltip_ = text + "\nZoom in for each trader. Right-click: what they trade and prices";
                hovered_traders_.clear();
                for (const auto* t : list) hovered_traders_.push_back(*t);
                continue;
            }
            for (const auto* t : list) {
                const ImVec2 s = ToScreen(GameToWorld(o, t->x, t->y));
                if (!Inside(s)) continue;
                const char* label = traders::KindShort(static_cast<traders::Kind>(t->kind));
                const ImVec2 ts = TextSize(font, 11.0f, label);
                const ImVec2 a(s.x - ts.x / 2 - 3, s.y - ts.y / 2 - 1), b(s.x + ts.x / 2 + 3, s.y + ts.y / 2 + 1);
                d->AddRectFilled(ImVec2(a.x - 1, a.y - 1), ImVec2(b.x + 1, b.y + 1), IM_COL32(0, 0, 0, 210), 4.0f);
                d->AddRectFilled(a, b, traders::KindColor(static_cast<traders::Kind>(t->kind)), 3.0f);
                d->AddText(font, 11.0f, ImVec2(s.x - ts.x / 2, s.y - ts.y / 2), IM_COL32(15, 15, 15, 255), label);
                const bool over = mouse_on_map_ && mouse.x >= a.x - 2 && mouse.x <= b.x + 2 && mouse.y >= a.y - 2 && mouse.y <= b.y + 2;
                if (!over) continue;
                tooltip_ = std::format("{}\n{}\n{}\nRight-click: what it trades and prices", TraderLine(*t), game_text::MapName(t->map_id),
                                       traders::KindDescription(static_cast<traders::Kind>(t->kind)));
                hovered_traders_.assign(1, *t);
            }
        }
    }

    // --- Collectors -------------------------------------------------------------------------------

    bool CollectorFilter()
    {
        bool c = false;
        ImGui::PushStyleColor(ImGuiCol_CheckMark, collectors::KindColor({.kinds = world_map_data::kGeneralCollector}));
        c |= ImGui::Checkbox(TR("General collectors"), &settings_.general_collectors);
        ImGui::PopStyleColor();
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_CheckMark, collectors::KindColor({.kinds = world_map_data::kArmorCollector}));
        c |= ImGui::Checkbox(TR("Armor collectors"), &settings_.armor_collectors);
        ImGui::PopStyleColor();
        return c;
    }

    // --- Monthly treasure chests --------------------------------------------------------------------

    bool RecordChests(const Snapshot& s)
    {
        bool changed = false;
        if (!s.chests.empty()) {
            const auto& c = s.chests.front();
            const auto it = std::ranges::find(settings_.chest_spots, s.map_id, &RecordedChestSpot::map_id);
            if (it == settings_.chest_spots.end()) {
                settings_.chest_spots.push_back({s.map_id, c.x, c.y});
                changed = true;
            }
        }
        std::vector<ChestEvent> events;
        {
            std::scoped_lock lock(chest_mutex_);
            events.swap(chest_events_);
        }
        for (const auto& e : events) {
            const auto it = std::ranges::find_if(settings_.chest_opens, [&](const RecordedChestOpen& r) { return r.map_id == e.map_id && r.character == e.character; });
            if (it == settings_.chest_opens.end()) settings_.chest_opens.push_back({e.character, e.map_id, e.time});
            else it->opened = e.time;
            const auto spot = std::ranges::find(settings_.chest_spots, e.map_id, &RecordedChestSpot::map_id);
            if (spot == settings_.chest_spots.end()) settings_.chest_spots.push_back({e.map_id, e.x, e.y});
            changed = true;
        }
        return changed;
    }

    void DrawChests(ImDrawList* d)
    {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        for (const auto& t : kTreasures) {
            const auto map_id = static_cast<uint32_t>(t.map);
            if (!OnContinent(map_id)) continue;
            ImVec2 w;
            bool approx = true;
            ImVec2 o;
            const auto spot = std::ranges::find(settings_.chest_spots, map_id, &RecordedChestSpot::map_id);
            if (spot != settings_.chest_spots.end() && Origin(map_id, &o)) {
                w = GameToWorld(o, spot->x, spot->y);
                approx = false;
            }
            else {
                ImVec2 bmin, bmax;
                if (!mg::WorldMapBounds(map_id, &bmin, &bmax)) continue;
                w = ImVec2((bmin.x + bmax.x) / 2, (bmin.y + bmax.y) / 2);
            }
            const auto open = std::ranges::find_if(settings_.chest_opens, [&](const RecordedChestOpen& r) { return r.map_id == map_id && r.character == character_; });
            const bool known = open != settings_.chest_opens.end();
            const bool ready = !known || now - open->opened >= int64_t{kTreasureDays} * 86400;
            const ImVec2 s = ToScreen(w);
            if (!Inside(s)) continue;
            const float size = 17.0f;
            // A small chest: green when it can be opened again, grey while it is on cooldown.
            const ImU32 col = ready ? IM_COL32(240, 190, 60, 255) : IM_COL32(130, 130, 130, 255);
            const ImVec2 a(s.x - size * 0.45f, s.y - size * 0.25f), b(s.x + size * 0.45f, s.y + size * 0.35f);
            d->AddRectFilled(ImVec2(a.x - 1.5f, a.y - size * 0.25f - 1.5f), ImVec2(b.x + 1.5f, b.y + 1.5f), IM_COL32(25, 18, 10, 230), 3.0f);
            d->AddRectFilled(a, b, col, 2.0f);
            d->AddRectFilled(ImVec2(a.x, a.y - size * 0.25f), ImVec2(b.x, a.y + 1.0f), IM_COL32(190, 130, 40, ready ? 255 : 150), 3.0f);
            d->AddRectFilled(ImVec2(s.x - 1.5f, a.y - 1.0f), ImVec2(s.x + 1.5f, a.y + size * 0.25f), IM_COL32(40, 30, 15, 255));
            if (approx) d->AddCircle(s, size * 0.7f, IM_COL32(255, 255, 255, 90), 0, 1.0f);
            if (!mouse_on_map_ || !Near(mouse, s, size * 0.6f)) continue;
            std::string text = std::format("{} ({})\n{}", t.kind, game_text::MapName(map_id), character_.empty() ? "" : character_);
            if (!known) {
                text += "\nLast opened: never (by this character)";
            }
            else {
                const int64_t days = (now - open->opened) / 86400;
                text += std::format("\nLast opened: {} ({} day{} ago)", FormatLocalTime(open->opened), days, days == 1 ? "" : "s");
                text += ready ? "\nReady again" : std::format("\nReady again about {}", FormatLocalTime(open->opened + int64_t{kTreasureDays} * 86400));
            }
            if (approx) text += "\nApproximate spot until you have seen it with GWR SAK running";
            tooltip_ = text;
        }
    }

    // --- Pre-Searing quest givers -----------------------------------------------------------------

    // Givers near you: where they stand, for an exact figure on the world map.
    bool RecordPreGivers(const Snapshot& s)
    {
        bool changed = false;
        for (const auto& n : s.npcs) {
            if (n.boss) continue;
            const auto& english = game_text::AgentName(n.agent_id, game_text::kEnglish);
            if (english.empty()) continue;
            const bool wanted = std::ranges::any_of(pre_searing::Givers(), [&](const pre_searing::Giver& g) {
                return static_cast<uint32_t>(g.map) == s.map_id && g.name == english;
            }) || std::ranges::any_of(pre_searing_data::kTrainers, [&](const pre_searing_data::Trainer& t) {
                return static_cast<uint32_t>(t.map) == s.map_id && english == t.name;
            });
            if (!wanted) continue;
            const auto it = std::ranges::find_if(settings_.pre_givers, [&](const RecordedBoss& r) { return r.map_id == s.map_id && r.name == english; });
            if (it == settings_.pre_givers.end()) {
                settings_.pre_givers.push_back({english, s.map_id, n.x, n.y});
                changed = true;
            }
            else if (std::abs(it->x - n.x) > 200 || std::abs(it->y - n.y) > 200) {
                it->x = n.x;
                it->y = n.y;
                changed = true;
            }
        }
        return changed;
    }

    // The kind of foe a name stands for: its creature type ("Charr" for every Charr variant).
    static std::string SpawnKind(const std::string& english)
    {
        const auto* e = enemy_armor::Embedded().Find(english);
        return enemy_list::FamilyOf(english, e ? std::string_view(e->type) : std::string_view());
    }

    // Enemies near you: the place each was first seen is its spawn. One mark per kind of foe (not per
    // variant) within one radar radius.
    bool RecordPreSpawns(const Snapshot& s)
    {
        if (s.map_id != pre_spawn_map_) {
            pre_spawn_map_ = s.map_id;
            pre_spawn_seen_.clear();
        }
        constexpr size_t kMaxSpawns = 4000;
        bool changed = false;
        for (const auto& e : s.pre_enemies) {
            if (!pre_spawn_seen_.insert(e.agent_id).second) continue;  // moved since: not its spawn any more
            const auto& name = game_text::AgentName(e.agent_id, game_text::kEnglish);
            if (name.empty() || name == " " || settings_.pre_spawns.size() >= kMaxSpawns) continue;
            const std::string kind = SpawnKind(name);
            if (enemy_list::HasMarkNear(settings_.pre_spawns, s.map_id, kind, e.x, e.y)) continue;
            settings_.pre_spawns.push_back({kind, s.map_id, e.x, e.y, e.level});
            changed = true;
        }
        return changed;
    }

    static ImU32 SpawnColor(const std::string& name)
    {
        uint32_t h = 2166136261u;
        for (const char c : name) h = (h ^ static_cast<uint8_t>(c)) * 16777619u;
        float r, g, b;
        ImGui::ColorConvertHSVtoRGB(static_cast<float>(h % 360) / 360.0f, 0.75f, 1.0f, r, g, b);
        return IM_COL32(static_cast<int>(r * 255), static_cast<int>(g * 255), static_cast<int>(b * 255), 255);
    }

    void DrawPreSpawns(ImDrawList* d)
    {
        if (settings_.pre_spawns.empty()) return;
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const float rad = std::lerp(3.5f, 6.0f, std::clamp(ctx_->zoom, 0.0f, 1.0f));
        const RecordedSpawn* hit = nullptr;
        for (const auto& sp : settings_.pre_spawns) {
            ImVec2 o;
            if (!OnContinent(sp.map_id) || !Origin(sp.map_id, &o)) continue;
            const ImVec2 s = ToScreen(GameToWorld(o, sp.x, sp.y));
            if (!Inside(s)) continue;
            d->AddCircleFilled(s, rad + 1.5f, IM_COL32(0, 0, 0, 200));
            d->AddCircleFilled(s, rad, SpawnColor(sp.name));
            if (mouse_on_map_ && Near(mouse, s, rad + 2.0f)) hit = &sp;
        }
        if (!hit) return;
        const int n = static_cast<int>(std::ranges::count_if(settings_.pre_spawns, [&](const RecordedSpawn& r) { return r.map_id == hit->map_id && r.name == hit->name; }));
        hovered_pre_spawn_ = HoveredPreSpawn{hit->name, hit->map_id, hit->level, n};
    }

    void DrawPreSpawnTooltip(const HoveredPreSpawn& h)
    {
        ImGui::BeginTooltip();
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(SpawnColor(h.name)), "%s", h.name.c_str());
        ImGui::TextColored(Vec4(ui::color::TextSecondary), "%s", game_text::MapName(h.map_id).c_str());
        if (h.level) ImGui::TextDisabled(TR("Level %u"), h.level);
        ImGui::TextDisabled(TR("%d spawn spots seen in this area"), h.spawns);
        ImGui::EndTooltip();
    }

    // The quest log of a pre-Searing character: what is under way, and what was handed in (a finished
    // quest that has left the log).
    bool TrackPreQuests(const Snapshot& s)
    {
        if (!s.quest_log) return false;
        if (pre_log_character_ != character_) {
            pre_log_character_ = character_;
            pre_log_.clear();
            pre_log_map_ = 0;
        }
        std::map<std::string, bool> now;
        for (const auto& q : s.pre_quests) {
            if (!q.name.empty() && pre_searing::FindQuest(q.name)) now[q.name] = q.completed;
        }
        bool changed = false;
        // Same area as last time: a quest that left the log was handed in or abandoned; only a finished one counts.
        if (pre_log_map_ == s.map_id) {
            for (const auto& [name, completed] : pre_log_) {
                if (!completed || now.contains(name) || PreQuestDone(name)) continue;
                settings_.pre_quests_done.push_back({character_, name});
                changed = true;
            }
        }
        // A finished quest still in the log that was left at the quest giver counts when it is handed in later.
        pre_log_ = std::move(now);
        pre_log_map_ = s.map_id;
        return changed;
    }

    [[nodiscard]] bool PreQuestDone(const std::string& name) const
    {
        return std::ranges::any_of(settings_.pre_quests_done, [&](const RecordedQuestDone& d) { return d.character == character_ && d.quest == name; });
    }

    // Where a giver stands on the world map: as seen (exact), else spread around the middle of its area.
    [[nodiscard]] bool PreGiverPosition(const pre_searing::Giver& g, ImVec2* world, bool* approx) const
    {
        return PreNpcPosition(static_cast<uint32_t>(g.map), g.name, world, approx);
    }

    [[nodiscard]] bool PreNpcPosition(uint32_t map, const std::string& name, ImVec2* world, bool* approx) const
    {
        const auto seen = std::ranges::find_if(settings_.pre_givers, [&](const RecordedBoss& r) { return r.map_id == map && r.name == name; });
        ImVec2 o;
        if (seen != settings_.pre_givers.end() && Origin(map, &o)) {
            *world = GameToWorld(o, seen->x, seen->y);
            *approx = false;
            return true;
        }
        *approx = true;
        ImVec2 bmin, bmax;
        if (!mg::WorldMapBounds(map, &bmin, &bmax)) return false;
        *world = ImVec2((bmin.x + bmax.x) / 2, (bmin.y + bmax.y) / 2);
        return true;
    }

    static ImU32 PreStateColor(pre_searing::State st)
    {
        switch (st) {
            case pre_searing::State::Available: return IM_COL32(90, 220, 100, 255);
            case pre_searing::State::InLog: return IM_COL32(245, 200, 70, 255);
            case pre_searing::State::Locked: return IM_COL32(235, 85, 80, 255);
            default: return IM_COL32(150, 150, 150, 255);
        }
    }

    // A person: head and shoulders.
    static void DrawFigure(ImDrawList* d, ImVec2 c, float size, ImU32 col, bool approx)
    {
        const float r = size * 0.5f;
        d->AddCircleFilled(c, r + 2.0f, IM_COL32(0, 0, 0, approx ? 150 : 210));
        const ImU32 fill = approx ? WithAlpha(col, 150) : col;
        d->AddCircleFilled(ImVec2(c.x, c.y - r * 0.38f), r * 0.28f, fill);
        d->AddRectFilled(ImVec2(c.x - r * 0.52f, c.y + r * 0.0f), ImVec2(c.x + r * 0.52f, c.y + r * 0.62f), fill, r * 0.3f);
        if (approx) d->AddCircle(c, r + 2.0f, IM_COL32(255, 255, 255, 110), 0, 1.0f);
    }

    void DrawPreGivers(ImDrawList* d)
    {
        if (character_.empty()) return;
        std::set<std::string> done_raw, in_log;
        for (const auto& r : settings_.pre_quests_done) {
            if (r.character == character_) done_raw.insert(r.quest);
        }
        for (const auto& [name, completed] : pre_log_) in_log.insert(name);
        const auto done = pre_searing::ImpliedDone(done_raw, in_log);
        // Givers not seen yet share the middle of their area: fan them out.
        std::map<uint32_t, int> unseen_count, unseen_index;
        for (const auto& g : pre_searing::Givers()) {
            ImVec2 w;
            bool approx = false;
            if (OnContinent(static_cast<uint32_t>(g.map)) && PreGiverPosition(g, &w, &approx) && approx && settings_.show_pre_unfound) ++unseen_count[static_cast<uint32_t>(g.map)];
        }
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const float size = std::lerp(16.0f, 22.0f, std::clamp(ctx_->zoom, 0.0f, 1.0f));
        for (const auto& g : pre_searing::Givers()) {
            const auto map = static_cast<uint32_t>(g.map);
            ImVec2 w;
            bool approx = false;
            if (!OnContinent(map) || !PreGiverPosition(g, &w, &approx)) continue;
            if (approx && !settings_.show_pre_unfound) continue;
            ImVec2 s = ToScreen(w);
            if (approx) {
                const int n = unseen_count[map], i = unseen_index[map]++;
                if (n > 1) {
                    const float a = 2.0f * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(n);
                    const float radius = size * 0.45f * static_cast<float>(n);
                    s.x += std::cos(a) * radius;
                    s.y += std::sin(a) * radius;
                }
            }
            if (!Inside(s)) continue;
            DrawFigure(d, s, size, PreStateColor(pre_searing::Overall(g, done, in_log)), approx);
            if (!mouse_on_map_ || !Near(mouse, s, size * 0.55f)) continue;
            hovered_pre_giver_ = HoveredPreGiver{&g, map, approx};
            hovered_giver_ = WikiMenu{g.name, map, {}, {}, g.name};
        }
        pre_done_cache_ = done;
        pre_in_log_cache_ = in_log;
        if (settings_.show_pre_trainers) DrawPreTrainers(d, size);
    }

    static ImU32 ProfessionBadgeColor(int prof)
    {
        return prof == 0 ? IM_COL32(230, 200, 90, 255) : party_window::ProfessionColor(static_cast<uint32_t>(prof));
    }

    // Skill trainers: a disc with the profession's letters, next to where a quest giver may stand.
    void DrawPreTrainers(ImDrawList* d, float size)
    {
        ImFont* font = sdk::Host().font_bold;
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        std::map<uint32_t, int> unseen_count, unseen_index;
        for (const auto& t : pre_searing_data::kTrainers) {
            ImVec2 w;
            bool approx = false;
            if (OnContinent(static_cast<uint32_t>(t.map)) && PreNpcPosition(static_cast<uint32_t>(t.map), t.name, &w, &approx) && approx && settings_.show_pre_unfound) ++unseen_count[static_cast<uint32_t>(t.map)];
        }
        const float r = size * 0.5f;
        for (const auto& t : pre_searing_data::kTrainers) {
            const auto map = static_cast<uint32_t>(t.map);
            ImVec2 w;
            bool approx = false;
            if (!OnContinent(map) || !PreNpcPosition(map, t.name, &w, &approx)) continue;
            if (approx && !settings_.show_pre_unfound) continue;
            ImVec2 s = ToScreen(w);
            if (approx) {
                const int n = unseen_count[map], i = unseen_index[map]++;
                const float a = 2.0f * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(std::max(n, 1)) + 0.5f;
                const float radius = size * (0.8f + 0.25f * static_cast<float>(n));
                s.x += std::cos(a) * radius;
                s.y += std::sin(a) * radius;
            }
            else {
                s.x += size * 0.75f;
                s.y -= size * 0.55f;
            }
            if (!Inside(s)) continue;
            const ImU32 col = ProfessionBadgeColor(t.profession);
            d->AddCircleFilled(s, r + 1.5f, IM_COL32(0, 0, 0, approx ? 150 : 220));
            d->AddCircleFilled(s, r, approx ? WithAlpha(col, 160) : col);
            if (t.secondary) d->AddCircle(s, r + 1.5f, IM_COL32(255, 255, 255, 255), 0, 2.0f);
            const char* letters = kProfessionShort[t.profession == 0 ? 0 : t.profession];
            const char* label = t.profession == 0 ? "All" : letters;
            const ImVec2 ts = TextSize(font, r * 1.0f, label);
            d->AddText(font, r * 1.0f, ImVec2(s.x - ts.x / 2, s.y - ts.y / 2), IM_COL32(255, 255, 255, 255), label);
            if (!mouse_on_map_ || !Near(mouse, s, r + 2)) continue;
            hovered_trainer_ = HoveredTrainer{&t, map, approx};
            hovered_giver_ = WikiMenu{t.name, map, {}, {}, t.name};
        }
    }

    void DrawTrainerTooltip(const HoveredTrainer& h)
    {
        const auto& t = *h.trainer;
        ImGui::BeginTooltip();
        ImGui::TextColored(Vec4(ProfessionBadgeColor(t.profession)), "%s", t.name);
        ImGui::TextColored(Vec4(ui::color::TextSecondary), "%s", game_text::MapName(h.map_id).c_str());
        if (h.approx) ImGui::TextDisabled("%s", TR("Not found yet: somewhere in this area."));
        ImGui::TextUnformatted(t.secondary ? TR("Skill trainer: primary and secondary profession") : TR("Skill trainer: primary profession only"));
        ImGui::Separator();
        std::string_view list = t.skills;
        if (list.empty()) ImGui::TextDisabled("%s", TR("The wiki lists no skills for this trainer."));
        while (!list.empty()) {
            const auto semi = list.find(';');
            ImGui::BulletText("%s", std::string(list.substr(0, semi)).c_str());
            if (semi == std::string_view::npos) break;
            list.remove_prefix(semi + 1);
        }
        ImGui::TextDisabled("%s", TR("Right-click: wiki link"));
        ImGui::EndTooltip();
    }

    void DrawPreGiverTooltip(const HoveredPreGiver& h)
    {
        ImGui::BeginTooltip();
        ImGui::TextColored(Vec4(ui::color::Text), "%s", h.giver->name.c_str());
        ImGui::TextColored(Vec4(ui::color::TextSecondary), "%s", game_text::MapName(h.map_id).c_str());
        if (h.approx) ImGui::TextDisabled("%s", TR("Not found yet: somewhere in this area."));
        ImGui::Separator();
        for (const auto* q : h.giver->quests) {
            const auto st = pre_searing::StateOf(*q, pre_done_cache_, pre_in_log_cache_);
            const char* tag = st == pre_searing::State::Done ? TR("done") : st == pre_searing::State::InLog ? TR("taken") : st == pre_searing::State::Locked ? TR("not available yet") : TR("available");
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(PreStateColor(st)), "%s%s  (%s)", q->primary ? "* " : "", q->name, tag);
        }
        ImGui::TextDisabled("%s", TR("Right-click: wiki link"));
        ImGui::EndTooltip();
    }

    // Collectors near you: where they stand, for an exact bag on the world map.
    bool RecordCollectors(const Snapshot& s)
    {
        bool changed = false;
        for (const auto& n : s.npcs) {
            if (n.boss) continue;
            const auto& english = game_text::AgentName(n.agent_id, game_text::kEnglish);
            const auto* c = collectors::Find(english, s.map_id);
            if (!c) continue;
            const std::string name = c->name;
            const auto it = std::ranges::find_if(settings_.collectors, [&](const RecordedBoss& r) { return r.map_id == s.map_id && r.name == name; });
            if (it == settings_.collectors.end()) {
                settings_.collectors.push_back({name, s.map_id, n.x, n.y});
                changed = true;
            }
            else if (std::abs(it->x - n.x) > 200 || std::abs(it->y - n.y) > 200) {
                it->x = n.x;
                it->y = n.y;
                changed = true;
            }
        }
        return changed;
    }

    // Where a collector stands on the world map: as seen (exact), else from the wiki's map picture of
    // its area, else at its outpost or in the middle of its area (approx).
    [[nodiscard]] bool CollectorPosition(const world_map_data::Collector& c, ImVec2* world, uint32_t* map_id, bool* approx) const
    {
        const auto home = static_cast<uint32_t>(c.map);
        const RecordedBoss* seen = nullptr;
        for (const auto& r : settings_.collectors) {
            if (r.name != c.name) continue;
            if (r.map_id == home || !seen) seen = &r;
        }
        ImVec2 o;
        if (seen && (seen->map_id == home || collectors::Find(collectors::GameName(c.name), seen->map_id) == &c) && Origin(seen->map_id, &o)) {
            *world = GameToWorld(o, seen->x, seen->y);
            *map_id = seen->map_id;
            *approx = false;
            return true;
        }
        *map_id = home;
        *approx = true;
        if (c.has_spot) {
            if (const auto fit = WikiPlacement(home)) {
                *world = ImVec2(fit->X(c.x), fit->Y(c.y));
                return true;
            }
        }
        const auto* info = GW::Map::GetMapInfo(c.map);
        if (info && IsOutpost(info) && (info->x || info->y)) {
            *world = MarkerPoint(info);
            return true;
        }
        ImVec2 bmin, bmax;
        if (!mg::WorldMapBounds(home, &bmin, &bmax)) return false;
        *world = ImVec2((bmin.x + bmax.x) / 2, (bmin.y + bmax.y) / 2);
        return true;
    }

    // Zoomed out: one bag per area with the number of collectors; zoomed in: a bag per collector.
    void DrawCollectors(ImDrawList* d)
    {
        struct Placed {
            const world_map_data::Collector* c;
            ImVec2 world;
            bool approx;
        };
        std::map<uint32_t, std::vector<Placed>> by_map;
        for (const auto& c : world_map_data::kCollectors) {
            if (!collectors::Shown(c, settings_.general_collectors, settings_.armor_collectors)) continue;
            ImVec2 w;
            uint32_t map_id = 0;
            bool approx = true;
            if (!OnContinent(static_cast<uint32_t>(c.map)) || !CollectorPosition(c, &w, &map_id, &approx)) continue;
            by_map[map_id].push_back({&c, w, approx});
        }
        ImFont* font = sdk::Host().font_bold;
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const bool grouped = ctx_->zoom < 1.0f;
        for (auto& [map_id, list] : by_map) {
            if (grouped) {
                ImVec2 sum;
                bool armor = false, general = false;
                for (const auto& p : list) {
                    sum.x += p.world.x;
                    sum.y += p.world.y;
                    armor |= (p.c->kinds & world_map_data::kArmorCollector) != 0;
                    general |= (p.c->kinds & world_map_data::kGeneralCollector) != 0;
                }
                const auto n = static_cast<float>(list.size());
                const ImVec2 s = ToScreen(ImVec2(sum.x / n, sum.y / n));
                if (!Inside(s)) continue;
                const world_map_data::Collector kind{.kinds = static_cast<uint8_t>(general ? world_map_data::kGeneralCollector : world_map_data::kArmorCollector)};
                const float size = 15.0f;
                mg::DrawBag(d, s, size, collectors::KindColor(kind));
                if (list.size() > 1) {
                    const std::string count = std::to_string(list.size());
                    OutlinedText(d, font, 10.0f, ImVec2(s.x + size * 0.3f, s.y - size * 0.1f), IM_COL32(255, 235, 200, 255), count.c_str());
                }
                if (!mouse_on_map_ || !Near(mouse, s, size * 0.6f)) continue;
                std::string text = "Collectors in " + game_text::MapName(map_id);
                for (const auto& p : list) {
                    text += std::format("\n  {} ({})", collectors::GameName(p.c->name), *p.c->collects ? p.c->collects : collectors::KindName(*p.c));
                }
                tooltip_ = text + "\nZoom in for each collector. Right-click: items and wiki links";
                hovered_collectors_.clear();
                for (const auto& p : list) hovered_collectors_.push_back({p.c, map_id, p.world, p.approx});
                continue;
            }
            // Collectors without a spot of their own (outposts, dungeons) side by side.
            int loose = 0;
            const int loose_count = static_cast<int>(std::ranges::count_if(list, [](const Placed& p) { return p.approx && !p.c->has_spot; }));
            for (const auto& p : list) {
                ImVec2 s = ToScreen(p.world);
                const float size = 18.0f;
                if (p.approx && !p.c->has_spot) s.x += (static_cast<float>(loose++) - static_cast<float>(loose_count - 1) / 2) * size * 0.8f;
                if (!Inside(s)) continue;
                mg::DrawBag(d, s, size, collectors::KindColor(*p.c));
                if (p.approx) d->AddCircle(ImVec2(s.x, s.y + size * 0.1f), size * 0.62f, IM_COL32(255, 255, 255, 90), 0, 1.0f);
                if (mouse_on_map_ && Near(mouse, s, size * 0.55f)) {
                    hovered_collector_ = HoveredCollector{p.c, map_id, p.approx};
                    hovered_collectors_ = {{p.c, map_id, p.world, p.approx}};
                }
            }
        }
    }

    // Kamadan trader prices, loaded on a worker thread at most every 10 minutes (retried after a minute).
    void RefreshQuotes()
    {
        if (!settings_.trader_prices || fetching_quotes_) return;
        const auto now = Clock::now();
        if (quotes_failed_.exchange(false)) quotes_requested_ = now - kQuoteInterval + std::chrono::minutes(1);
        if (quotes_requested_.time_since_epoch().count() != 0 && now - quotes_requested_ < kQuoteInterval) return;
        if (quote_thread_.joinable()) quote_thread_.join();
        quotes_requested_ = now;
        fetching_quotes_ = true;
        quote_thread_ = std::thread([this] {
            const auto response = http::Get(L"https://kamadan.gwtoolbox.com/trader_quotes", 10000);
            auto parsed = response.ok ? world_overlay::ParseTraderQuoteTable(response.body) : world_overlay::TraderQuoteTable{};
            const bool ok = !parsed.buy.empty() || !parsed.sell.empty();
            {
                std::scoped_lock lock(quote_mutex_);
                if (ok) {
                    quotes_ = std::move(parsed);
                    quotes_at_ = Clock::now();
                    quote_error_.clear();
                }
                else {
                    quote_error_ = response.ok ? "unexpected answer" : response.error;
                }
            }
            if (!ok) quotes_failed_ = true;
            fetching_quotes_ = false;
        });
    }

    void DrawTraderPrices(traders::Kind kind)
    {
        const auto items = traders::QuotedItems(kind);
        if (items.empty()) return;
        ImGui::SeparatorText(TR("Kamadan trader prices"));
        if (!settings_.trader_prices) {
            ImGui::TextDisabled(TR("Turned off in the World Map settings."));
            return;
        }
        RefreshQuotes();
        std::scoped_lock lock(quote_mutex_);
        if (quotes_.buy.empty() && quotes_.sell.empty()) {
            if (fetching_quotes_) ImGui::TextDisabled(TR("Loading..."));
            else ImGui::TextColored(ui::ToVec4(ui::color::Warning), TR("Not available: %s"), quote_error_.empty() ? TR("no answer") : quote_error_.c_str());
            return;
        }
        const auto age = std::chrono::duration_cast<std::chrono::minutes>(Clock::now() - quotes_at_).count();
        ImGui::TextColored(Vec4(ui::color::TextMuted), TR("From kamadan.gwtoolbox.com, %lld min ago.%s"), static_cast<long long>(age),
                           kind == traders::Kind::MaterialTrader ? TR(" Per stack of 10.") : "");
        if (items.size() > 16) ui::SearchBox("##trader_filter", &quote_filter_, TR("Filter"), 300.0f);
        const float height = std::min(items.size(), size_t{16}) * (ImGui::GetTextLineHeightWithSpacing() + 2.0f) + ImGui::GetFrameHeight();
        constexpr ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV;
        if (!ImGui::BeginTable("##trader_prices", 3, flags, ImVec2(380.0f, height))) return;
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(TR("Item"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(TR("You pay"));
        ImGui::TableSetupColumn(TR("You get"));
        ImGui::TableHeadersRow();
        const std::string_view filter = text::Trim(quote_filter_);
        auto price = [](const std::map<std::string, uint32_t, std::less<>>& table, const char* id) {
            const auto it = table.find(std::string_view(id));
            if (it == table.end()) ImGui::TextDisabled("-");
            else ImGui::TextUnformatted(inventory::FormatGold(it->second).c_str());
        };
        for (const auto* e : items) {
            if (!filter.empty() && !text::ContainsIgnoreCase(e->name, filter)) continue;
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushID(e->id);
            ImGui::TextUnformatted(e->name);
            ImGui::SameLine();
            if (ui::WikiButton()) wiki_cache::Open(e->name);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Click: open %s in the Guild Wars Wiki"), e->name);
            ImGui::PopID();
            ImGui::TableNextColumn();
            price(quotes_.buy, e->id);
            ImGui::TableNextColumn();
            price(quotes_.sell, e->id);
        }
        ImGui::EndTable();
    }

    void DrawTraderInfo(const RecordedTrader& t)
    {
        const auto kind = static_cast<traders::Kind>(t.kind);
        const char* kind_name = traders::KindName(kind);
        ImGui::PushFont(sdk::Host().font_bold, ui::kFontSizeTitle);
        ImGui::TextUnformatted(t.name.empty() ? kind_name : t.name.c_str());
        ImGui::PopFont();
        ImGui::TextColored(Vec4(traders::KindColor(static_cast<traders::Kind>(t.kind))), "%s", kind_name);
        ImGui::SameLine();
        ImGui::TextColored(Vec4(ui::color::TextSecondary), "- %s", game_text::MapName(t.map_id).c_str());
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 380.0f);
        ImGui::TextColored(Vec4(ui::color::TextMuted), "%s", traders::KindDescription(kind));
        ImGui::PopTextWrapPos();
        ImGui::Separator();
        const auto* info = GW::Map::GetMapInfo(static_cast<MapID>(t.map_id));
        if (info && IsOutpost(info) && t.map_id != here_map_ && GW::Map::GetIsMapUnlocked(static_cast<MapID>(t.map_id))) {
            if (ImGui::Selectable(TRF("Travel to {}", game_text::MapName(t.map_id)).c_str())) {
                const uint32_t map_id = t.map_id;
                GW::GameThread::Enqueue([map_id] { GW::Map::Travel(static_cast<MapID>(map_id)); });
                sdk::Toast(sdk::LogLevel::Info, TR("Travelling to ") + game_text::MapName(map_id));
            }
        }
        ImVec2 o;
        if (Origin(t.map_id, &o) && ImGui::Selectable(TR("Set a marker here (easyQuest guides you)"))) {
            const ImVec2 w = GameToWorld(o, t.x, t.y);
            CustomMarker m;
            m.map_id = t.map_id;
            m.x = w.x;
            m.y = w.y;
            m.items = TraderLine(t);
            AddMarker(std::move(m));
        }
        if (ui::WikiButton()) wiki_cache::Open(kind_name);
        DrawTraderPrices(kind);
    }

    // Right-click menu on traders: one trader directly; several (an area's coin) as a submenu each.
    void DrawTraderMenu()
    {
        if (menu_.traders.size() == 1) {
            DrawTraderInfo(menu_.traders.front());
            return;
        }
        ImGui::PushFont(sdk::Host().font_bold, ui::kFontSizeTitle);
        ImGui::Text(TR("Traders in %s"), game_text::MapName(menu_.map_id).c_str());
        ImGui::PopFont();
        ImGui::Separator();
        for (size_t i = 0; i < menu_.traders.size(); ++i) {
            const auto& t = menu_.traders[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::PushStyleColor(ImGuiCol_Text, traders::KindColor(static_cast<traders::Kind>(t.kind)));
            const bool open = ImGui::BeginMenu(TraderLine(t).c_str());
            ImGui::PopStyleColor();
            if (open) {
                DrawTraderInfo(t);
                ImGui::EndMenu();
            }
            ImGui::PopID();
        }
    }

    // --- Green items ------------------------------------------------------------------------------

    [[nodiscard]] bool GreenItemShown(const world_map_data::GreenItem& item) const
    {
        if (!settings_.greens_my_professions || item.profession == 0) return true;
        const auto* me = GW::Agents::GetControlledCharacter();
        return !me || item.profession == static_cast<uint32_t>(me->primary) || item.profession == static_cast<uint32_t>(me->secondary);
    }

    // Items of a drop that pass the profession filter, one per line.
    std::string DropItems(const world_map_data::GreenDrop& drop, int* count = nullptr) const
    {
        std::string out;
        int n = 0;
        for (uint16_t i = 0; i < drop.item_count; ++i) {
            const auto& item = world_map_data::kGreenItems[drop.item_first + i];
            if (!GreenItemShown(item)) continue;
            out += std::format("\n    {}{}{}", item.name, item.profession ? " - " : "", item.profession ? kProfessionShort[item.profession] : "");
            ++n;
        }
        if (count) *count = n;
        return out;
    }

    // The same items' names on one line, for the label under the boss.
    std::string GreenItemNames(const world_map_data::GreenDrop& drop) const
    {
        std::string out;
        for (uint16_t i = 0; i < drop.item_count; ++i) {
            const auto& item = world_map_data::kGreenItems[drop.item_first + i];
            if (!GreenItemShown(item)) continue;
            if (!out.empty()) out += ", ";
            out += item.name;
        }
        return out;
    }

    // Where the wiki's map picture of an area lies on the world map: fitted to its elite bosses and
    // outposts; with fewer than two of them, stretched to the width of the area's world map bounds.
    [[nodiscard]] std::optional<carto::ImageFit> WikiPlacement(uint32_t map_id) const
    {
        if (const auto it = wiki_fits_.find(map_id); it != wiki_fits_.end()) return it->second;
        std::vector<carto::ImageAnchor> anchors;
        if (const auto it = Greens().wiki_elite_anchors.find(map_id); it != Greens().wiki_elite_anchors.end()) anchors = it->second;
        for (const auto& o : world_map_data::kWikiOutposts) {
            if (static_cast<uint32_t>(o.map) != map_id) continue;
            const auto* info = GW::Map::GetMapInfo(o.outpost);
            if (info && (info->x || info->y)) anchors.push_back({o.x, o.y, static_cast<float>(info->x), static_cast<float>(info->y)});
        }
        ImVec2 bmin, bmax;
        const bool bounds = mg::WorldMapBounds(map_id, &bmin, &bmax);
        auto fit = carto::FitImage(anchors);
        // A fit far off the area's size means the anchors were wrong.
        if (fit && bounds && (fit->scale < 0.5f * (bmax.x - bmin.x) || fit->scale > 2.0f * (bmax.x - bmin.x))) fit.reset();
        if (!fit && bounds) {
            fit = carto::ImageFit{bmax.x - bmin.x, bmin.x, bmin.y};
            if (anchors.size() == 1) {
                fit->ox = anchors[0].wx - fit->scale * anchors[0].px;
                fit->oy = anchors[0].wy - fit->scale * anchors[0].py;
            }
        }
        wiki_fits_.emplace(map_id, fit);
        return fit;
    }

    // Where a boss stands: seen with GWR SAK running, else from the elite boss list, else from the
    // wiki's map of the area (*approx: placed by fitting that picture, so off by a little).
    [[nodiscard]] bool BossPosition(std::string_view name, uint32_t map_id, ImVec2* world, bool* approx = nullptr) const
    {
        if (approx) *approx = false;
        for (const auto& b : settings_.bosses) {
            ImVec2 o;
            if (b.map_id == map_id && b.name == name && Origin(map_id, &o)) {
                *world = GameToWorld(o, b.x, b.y);
                return true;
            }
        }
        const auto& index = Greens();
        if (const auto it = index.elite_by_boss.find({map_id, name}); it != index.elite_by_boss.end() && !it->second->coords.empty()) {
            *world = ImVec2(it->second->coords.front().x, it->second->coords.front().y);
            return true;
        }
        const auto spot = index.wiki_by_boss.find({map_id, name});
        if (spot == index.wiki_by_boss.end()) return false;
        const auto fit = WikiPlacement(map_id);
        if (!fit) return false;
        *world = ImVec2(fit->X(spot->second->x), fit->Y(spot->second->y));
        if (approx) *approx = true;
        return true;
    }

    // A green boss ring under the mouse.
    struct HoveredGreen {
        std::string_view boss;
        uint32_t map_id = 0;
        bool approx = false;
    };

    [[nodiscard]] const world_map_data::GreenItem* FirstShownItem(const world_map_data::GreenDrop& drop) const
    {
        for (uint16_t i = 0; i < drop.item_count; ++i) {
            const auto& item = world_map_data::kGreenItems[drop.item_first + i];
            if (GreenItemShown(item)) return &item;
        }
        return nullptr;
    }

    // The item's inventory picture from the wiki ("<Item name>.png"); 0 while it loads.
    static ImTextureID GreenItemPicture(const world_map_data::GreenItem* item)
    {
        return item ? wiki_images::Texture(std::string(item->name) + ".png") : ImTextureID{};
    }

    // Green items this boss drops in this area that pass the profession filter.
    [[nodiscard]] std::vector<const world_map_data::GreenItem*> BossGreenItems(std::string_view boss, uint32_t map_id) const
    {
        std::vector<const world_map_data::GreenItem*> out;
        const auto& by_boss = Greens().drops_by_boss;
        const auto it = by_boss.find(boss);
        if (it == by_boss.end()) return out;
        for (const uint16_t di : it->second) {
            const auto& drop = world_map_data::kGreenDrops[di];
            if (!DropInMap(drop, map_id)) continue;
            for (uint16_t i = 0; i < drop.item_count; ++i) {
                const auto* item = &world_map_data::kGreenItems[drop.item_first + i];
                if (GreenItemShown(*item) && std::ranges::find(out, item) == out.end()) out.push_back(item);
            }
        }
        return out;
    }

    // The elite rows of this boss in this area (a boss can carry several elites).
    static std::vector<const world_map_data::EliteBossLocation*> BossElites(std::string_view boss, uint32_t map_id)
    {
        std::vector<const world_map_data::EliteBossLocation*> out;
        for (const auto& e : world_map_data::elite_boss_locations) {
            if (static_cast<uint32_t>(e.map_id) == map_id && boss == e.boss_name) out.push_back(&e);
        }
        return out;
    }

    // One tooltip line per green item: picture, name and profession, like the elite lines.
    static void GreenItemLine(const world_map_data::GreenItem& item)
    {
        const float h = ImGui::GetTextLineHeight() * 1.4f;
        if (const ImTextureID picture = GreenItemPicture(&item)) ImGui::Image(ImTextureRef(picture), ImVec2(h, h));
        else ImGui::Dummy(ImVec2(h, h));
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(Vec4(kGreen), "%s", item.name);
        if (item.profession) {
            ImGui::SameLine();
            ImGui::TextColored(Vec4(ui::color::TextMuted), "(%s)", kProfessionShort[item.profession]);
        }
    }

    void DrawGreenTooltip(const HoveredGreen& g)
    {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 26);
        ImGui::PushFont(sdk::Host().font_bold, ui::kFontSizeTitle);
        ImGui::TextUnformatted(g.boss.data(), g.boss.data() + g.boss.size());
        ImGui::PopFont();
        ImGui::TextColored(Vec4(ui::color::TextSecondary), "%s", game_text::MapName(g.map_id).c_str());
        ImGui::SeparatorText(TR("Green items"));
        for (const auto* item : BossGreenItems(g.boss, g.map_id)) GreenItemLine(*item);
        if (g.approx) ImGui::TextColored(Vec4(ui::color::TextMuted), TR("Spot from the wiki's map of the area."));
        ImGui::TextColored(Vec4(ui::color::TextMuted), TR("Right-click: wiki links"));
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }

    // A collector for the right-click menu: where its bag is drawn, for a marker.
    struct MenuCollector {
        const world_map_data::Collector* c;
        uint32_t map_id;
        ImVec2 world;
        bool approx;
    };

    // One menu row: picture, label, opens the wiki page when clicked; hovering it shows the picture large.
    static void WikiRow(ImTextureID picture, const char* label, ImU32 color, const std::string& page)
    {
        const float h = ImGui::GetTextLineHeight() * 1.4f;
        ImGui::PushID(label);
        if (picture) ImGui::Image(ImTextureRef(picture), ImVec2(h, h));
        else ImGui::Dummy(ImVec2(h, h));
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, color);
        const ImVec2 at = ImGui::GetCursorPos();
        if (ImGui::Selectable("##row", false, 0, ImVec2(0, h))) wiki_cache::Open(page);
        const bool hovered = ImGui::IsItemHovered();
        ImGui::SetCursorPos(ImVec2(at.x, at.y + (h - ImGui::GetTextLineHeight()) / 2));
        ImGui::TextUnformatted(label);
        ImGui::PopStyleColor();
        if (hovered && picture) {
            ImGui::BeginTooltip();
            ImGui::Image(ImTextureRef(picture), ImVec2(64, 64));
            ImGui::TextColored(Vec4(ui::color::TextMuted), TR("Click: open \"%s\" in the wiki"), page.c_str());
            ImGui::EndTooltip();
        }
        ImGui::PopID();
    }

    // One collector in the right-click menu: what it collects and offers, each a wiki link.
    void DrawCollectorInfo(const MenuCollector& m)
    {
        const auto& c = *m.c;
        const std::string name(collectors::GameName(c.name));
        ImGui::PushFont(sdk::Host().font_bold, ui::kFontSizeTitle);
        ImGui::TextUnformatted(name.c_str());
        ImGui::PopFont();
        ImGui::TextColored(Vec4(collectors::KindColor(c)), "%s", collectors::KindName(c));
        ImGui::SameLine();
        ImGui::TextColored(Vec4(ui::color::TextSecondary), "- %s", game_text::MapName(m.map_id).c_str());
        if (m.approx) ImGui::TextColored(Vec4(ui::color::TextMuted), "%s", c.has_spot ? TR("Spot from the wiki's map: approximate.") : TR("Somewhere in this area."));
        ImGui::Separator();
        if (ImGui::Selectable(TR("Set a marker here (easyQuest guides you)"))) {
            CustomMarker marker;
            marker.map_id = m.map_id;
            marker.x = m.world.x;
            marker.y = m.world.y;
            marker.items = std::format("{}: {}", collectors::KindName(c), name);
            AddMarker(std::move(marker));
        }
        ImGui::Separator();
        ImGui::TextColored(Vec4(ui::color::TextSecondary), TR("Open in the Guild Wars Wiki"));
        ImGui::Separator();
        WikiRow({}, name.c_str(), ui::color::Text, c.name);
        if (*c.collects) {
            const std::string trophy = collectors::CollectedItem(c.collects);
            const std::string label = std::format("Collects: {}", c.collects);
            WikiRow(wiki_images::Texture(trophy + ".png"), label.c_str(), ui::color::Accent, trophy);
        }
        std::string_view rewards = c.rewards;
        bool header = false;
        while (!rewards.empty()) {
            const auto semi = rewards.find(';');
            std::string item(text::Trim(rewards.substr(0, semi)));
            rewards = semi == std::string_view::npos ? std::string_view{} : rewards.substr(semi + 1);
            if (item.empty()) continue;
            if (!std::exchange(header, true)) ImGui::SeparatorText(TR("Offers"));
            WikiRow(wiki_images::Texture(item + ".png"), item.c_str(), ui::color::Text, item);
        }
        if (*c.armor) {
            ImGui::SeparatorText(TR("Armor"));
            std::string_view armor = c.armor;
            while (!armor.empty()) {
                const auto semi = armor.find(';');
                const auto piece = text::Trim(armor.substr(0, semi));
                armor = semi == std::string_view::npos ? std::string_view{} : armor.substr(semi + 1);
                if (!piece.empty()) ImGui::BulletText("%.*s", static_cast<int>(piece.size()), piece.data());
            }
        }
    }

    // Right-click menu on collectors: one collector directly; several (an area's bag) as a submenu each.
    void DrawCollectorMenu()
    {
        if (menu_.collectors.size() == 1) {
            DrawCollectorInfo(menu_.collectors.front());
            return;
        }
        ImGui::PushFont(sdk::Host().font_bold, ui::kFontSizeTitle);
        ImGui::Text(TR("Collectors in %s"), game_text::MapName(menu_.map_id).c_str());
        ImGui::PopFont();
        ImGui::Separator();
        for (size_t i = 0; i < menu_.collectors.size(); ++i) {
            const auto& m = menu_.collectors[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::PushStyleColor(ImGuiCol_Text, collectors::KindColor(*m.c));
            const std::string label = std::format("{} ({})", collectors::GameName(m.c->name), *m.c->collects ? m.c->collects : collectors::KindName(*m.c));
            const bool open = ImGui::BeginMenu(label.c_str());
            ImGui::PopStyleColor();
            if (open) {
                DrawCollectorInfo(m);
                ImGui::EndMenu();
            }
            ImGui::PopID();
        }
    }

    // Right-click menu on a boss marker: its wiki page and those of its elites and green items.
    void DrawWikiMenu()
    {
        if (!ImGui::BeginPopup(kWikiMenuId)) return;
        if (!menu_.traders.empty()) {
            DrawTraderMenu();
            ImGui::EndPopup();
            return;
        }
        if (!menu_.collectors.empty()) {
            DrawCollectorMenu();
            ImGui::EndPopup();
            return;
        }
        const auto row = WikiRow;
        if (!menu_.giver_page.empty()) {
            ImGui::PushFont(sdk::Host().font_bold, ui::kFontSizeTitle);
            ImGui::TextUnformatted(menu_.boss.c_str());
            ImGui::PopFont();
            ImGui::TextColored(Vec4(ui::color::TextSecondary), "%s", TRF("Quest giver in {}", game_text::MapName(menu_.map_id)).c_str());
            ImGui::Separator();
            ImGui::TextColored(Vec4(ui::color::TextSecondary), TR("Open in the Guild Wars Wiki"));
            ImGui::Separator();
            row({}, menu_.boss.c_str(), ui::color::Text, menu_.giver_page);
            ImGui::EndPopup();
            return;
        }
        ImGui::PushFont(sdk::Host().font_bold, ui::kFontSizeTitle);
        ImGui::TextUnformatted(menu_.boss.c_str());
        ImGui::PopFont();
        const bool marked = FindBossMarker(menu_.boss, menu_.map_id) != settings_.markers.end();
        if (ImGui::Selectable(marked ? TR("Remove my marker here") : TR("Set a marker here (easyQuest guides you)"))) {
            ToggleBossMarker(menu_.boss, menu_.map_id, BossWorld(menu_.boss, menu_.map_id), 0);
        }
        ImGui::Separator();
        ImGui::TextColored(Vec4(ui::color::TextSecondary), TR("Open in the Guild Wars Wiki"));
        ImGui::Separator();
        row({}, menu_.boss.c_str(), ui::color::Text, menu_.boss);
        for (const auto* e : BossElites(menu_.boss, menu_.map_id)) {
            const auto* skill = GW::SkillbarMgr::GetSkillConstantData(e->skill_id);
            const uint32_t prof = skill ? static_cast<uint32_t>(skill->profession) : 0;
            const auto id = static_cast<uint32_t>(e->skill_id);
            const std::string label = "Elite: " + game_text::SkillName(id);
            const std::string& english = game_text::SkillName(id, game_text::kEnglish);
            row(skill ? gw_dat::Texture(skill->icon_file_id) : ImTextureID{}, label.c_str(), party_window::ProfessionColor(prof),
                english.empty() || english == " " ? game_text::SkillName(id) : english);
        }
        for (const auto* item : BossGreenItems(menu_.boss, menu_.map_id)) row(GreenItemPicture(item), item->name, kGreen, item->name);
        ImGui::EndPopup();
    }

    void DrawGreens(ImDrawList* d)
    {
        using namespace world_map_data;
        const auto& index = Greens();
        ImFont* font = sdk::Host().font_bold;
        const float size = 11.0f;
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const float ring = std::lerp(10.0f, 19.0f, std::clamp(ctx_->zoom, 0.0f, 1.0f));
        for (const auto& [map_id, drops] : index.drops_by_map) {
            const auto* info = GW::Map::GetMapInfo(static_cast<MapID>(map_id));
            if (!info || static_cast<int>(info->continent) != continent_) continue;
            for (const uint16_t di : drops) {
                const auto& drop = kGreenDrops[di];
                if (!FirstShownItem(drop)) continue;
                // A ring around each boss whose spot is known, with the items' names when zoomed in.
                if (drop.regular_foes) continue;
                for (uint16_t b = 0; b < drop.boss_count; ++b) {
                    const std::string_view boss = kGreenBosses[kGreenDropBosses[drop.boss_first + b]];
                    ImVec2 w;
                    bool approx = false;
                    if (!BossPosition(boss, map_id, &w, &approx)) continue;
                    const ImVec2 s = ToScreen(w);
                    if (!Inside(s)) continue;
                    d->AddCircle(s, ring + 1.5f, IM_COL32(0, 0, 0, 200), 0, 4.0f);
                    d->AddCircle(s, ring, kGreen, 0, 2.5f);
                    // The item's picture in the ring, unless an elite skill icon sits there.
                    const bool elite_here = !approx && EliteDrawnAt(boss, map_id);
                    const ImTextureID picture = elite_here ? ImTextureID{} : GreenItemPicture(FirstShownItem(drop));
                    if (picture) {
                        const float h = ring * 0.68f;
                        d->AddImage(ImTextureRef(picture), ImVec2(s.x - h, s.y - h), ImVec2(s.x + h, s.y + h));
                    }
                    else {
                        d->AddCircleFilled(s, 3.0f, kGreen);
                    }
                    if (ctx_->zoom >= 1.0f) {
                        const std::string names = GreenItemNames(drop);
                        const ImVec2 ts = TextSize(font, size, names.c_str());
                        OutlinedText(d, font, size, ImVec2(s.x - ts.x / 2, s.y + ring + 2), IM_COL32(170, 255, 170, 255), names.c_str());
                    }
                    // The middle of an exact spot belongs to the elite skill icon drawn there.
                    if (mouse_on_map_ && Near(mouse, s, ring + 3) && (!elite_here || !Near(mouse, s, ring * 0.6f))) {
                        hovered_green_ = HoveredGreen{boss, map_id, approx};
                    }
                }
            }
        }
    }

    // --- Elite bosses -----------------------------------------------------------------------------

    // Whether the elite markers' filters let this elite through.
    [[nodiscard]] bool EliteShown(const world_map_data::EliteBossLocation& boss, const GW::AgentLiving* me) const
    {
        const auto* skill = GW::SkillbarMgr::GetSkillConstantData(boss.skill_id);
        if (!skill) return false;
        const auto prof = static_cast<uint32_t>(skill->profession);
        const auto campaign = static_cast<uint32_t>(skill->campaign);
        if (prof < 11 && !((settings_.elite_professions >> prof) & 1)) return false;
        if (campaign < 4 && !((settings_.elite_campaigns >> campaign) & 1)) return false;
        if (settings_.hide_captured_elites && me && (static_cast<uint32_t>(me->primary) == prof || static_cast<uint32_t>(me->secondary) == prof) &&
            GW::SkillbarMgr::GetIsSkillLearnt(boss.skill_id)) {
            return false;
        }
        return !(settings_.only_locked_elites && GW::SkillbarMgr::GetIsSkillUnlocked(boss.skill_id));
    }

    // Whether an elite skill icon of this boss is drawn at the boss's spot in this area.
    [[nodiscard]] bool EliteDrawnAt(std::string_view boss, uint32_t map_id) const
    {
        if (!settings_.show_elites) return false;
        const auto* me = GW::Agents::GetControlledCharacter();
        for (const auto& e : world_map_data::elite_boss_locations) {
            if (static_cast<uint32_t>(e.map_id) == map_id && boss == e.boss_name && !e.coords.empty() && EliteShown(e, me)) return true;
        }
        return false;
    }

    void DrawElites(ImDrawList* d)
    {
        const auto* me = GW::Agents::GetControlledCharacter();
        const float zoom = std::clamp(ctx_->zoom, 0.0f, 1.0f);
        const float diamond = std::lerp(6.0f, 11.0f, zoom);
        const float icon_half = std::lerp(8.0f, 16.0f, zoom);  // GWToolbox: 16 to 32 px icons
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        std::map<MapID, int> stacked;
        for (const auto& boss : world_map_data::elite_boss_locations) {
            if (!OnContinent(static_cast<uint32_t>(boss.map_id))) continue;
            if (!EliteShown(boss, me)) continue;
            const auto* info = GW::Map::GetMapInfo(boss.map_id);
            const auto* skill = GW::SkillbarMgr::GetSkillConstantData(boss.skill_id);
            const auto prof = static_cast<uint32_t>(skill->profession);
            const ImU32 color = party_window::ProfessionColor(prof);
            const ImTextureID icon = settings_.elite_skill_icons ? gw_dat::Texture(skill->icon_file_id) : ImTextureID{};
            const float size = icon ? icon_half : diamond;
            auto draw = [&](ImVec2 world) {
                const ImVec2 s = ToScreen(world.x, world.y);
                if (icon) {
                    const ImVec2 a(s.x - size, s.y - size), b(s.x + size, s.y + size);
                    d->AddImage(ImTextureRef(icon), a, b);
                    d->AddRect(a, b, settings_.elite_profession_frame ? color : IM_COL32(0, 0, 0, 220), 0.0f, 2.0f);
                    if (mouse_on_map_ && mouse.x >= a.x && mouse.y >= a.y && mouse.x <= b.x && mouse.y <= b.y) {
                        hovered_boss_ = &boss;
                        hovered_boss_world_ = world;
                    }
                    return;
                }
                d->AddQuadFilled(ImVec2(s.x, s.y - size), ImVec2(s.x + size, s.y), ImVec2(s.x, s.y + size), ImVec2(s.x - size, s.y), color);
                d->AddQuad(ImVec2(s.x, s.y - size), ImVec2(s.x + size, s.y), ImVec2(s.x, s.y + size), ImVec2(s.x - size, s.y), IM_COL32(0, 0, 0, 220), 1.5f);
                if (mouse_on_map_ && std::abs(mouse.x - s.x) + std::abs(mouse.y - s.y) <= size) {
                    hovered_boss_ = &boss;
                    hovered_boss_world_ = world;
                }
            };
            if (boss.coords.empty()) {
                // Dungeons and the Realm of Torment have no area on the world map: line them up at the entrance.
                const ImVec2 base = MarkerPoint(info);
                const int slot = stacked[boss.map_id]++;
                const float step = size * 2.2f / PixelsPerUnit();
                draw(ImVec2(base.x - step * 2 + step * slot, base.y));
            }
            else {
                for (const auto& c : boss.coords) draw(ImVec2(c.x, c.y));
            }
        }
    }

    void DrawBossTooltip(const world_map_data::EliteBossLocation& boss)
    {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 26);
        ImGui::PushFont(sdk::Host().font_bold, ui::kFontSizeTitle);
        ImGui::TextUnformatted(boss.boss_name);
        ImGui::PopFont();
        ImGui::TextColored(Vec4(ui::color::TextSecondary), "%s", game_text::MapName(static_cast<uint32_t>(boss.map_id)).c_str());
        // The same boss can carry several elites (one table row each).
        for (const auto& other : world_map_data::elite_boss_locations) {
            if (other.map_id != boss.map_id || std::string_view(other.boss_name) != boss.boss_name) continue;
            const auto* skill = GW::SkillbarMgr::GetSkillConstantData(other.skill_id);
            const uint32_t prof = skill ? static_cast<uint32_t>(skill->profession) : 0;
            if (const ImTextureID icon = skill && settings_.elite_skill_icons ? gw_dat::Texture(skill->icon_file_id) : ImTextureID{}) {
                const float h = ImGui::GetTextLineHeight() * 1.4f;
                ImGui::Image(ImTextureRef(icon), ImVec2(h, h));
                ImGui::SameLine();
                ImGui::AlignTextToFramePadding();
            }
            ImGui::TextColored(Vec4(party_window::ProfessionColor(prof)), TR("Elite: %s (%s)"), game_text::SkillName(static_cast<uint32_t>(other.skill_id)).c_str(),
                               prof < 11 ? kProfessionShort[prof] : "?");
            if (GW::SkillbarMgr::GetIsSkillLearnt(other.skill_id)) {
                ImGui::SameLine();
                ImGui::TextColored(Vec4(ui::color::Success), "learnt");
            }
            else if (GW::SkillbarMgr::GetIsSkillUnlocked(other.skill_id)) {
                ImGui::SameLine();
                ImGui::TextColored(Vec4(ui::color::Success), TR("unlocked on account"));
            }
            else {
                ImGui::SameLine();
                ImGui::TextColored(Vec4(ui::color::Warning), TR("not unlocked"));
            }
        }
        if (boss.note) ImGui::TextColored(Vec4(ui::color::Warning), "%s", boss.note);
        // Green items of this boss in this area.
        if (const auto items = BossGreenItems(boss.boss_name, static_cast<uint32_t>(boss.map_id)); !items.empty()) {
            ImGui::SeparatorText(TR("Green items"));
            for (const auto* item : items) GreenItemLine(*item);
        }
        if (settings_.elite_wiki_details) DrawWikiDetails(boss.boss_name);
        ImGui::TextColored(Vec4(ui::color::TextMuted), TR("Right-click: wiki links"));
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }

    void DrawWikiDetails(const std::string& name)
    {
        const auto& lookup = wiki_.Get(name);
        if (lookup.state == wiki_cache::State::Loading) {
            ImGui::Separator();
            ImGui::TextColored(Vec4(ui::color::TextSecondary), TR("Loading skills and drops from the wiki..."));
            return;
        }
        if (lookup.state == wiki_cache::State::Failed) {
            ImGui::Separator();
            ImGui::TextColored(Vec4(ui::color::Error), TR("Could not load the wiki: %s"), lookup.error.c_str());
            return;
        }
        const auto& page = lookup.page;
        if (page.skills_used.empty() && page.items_dropped.empty()) {
            ImGui::Separator();
            ImGui::TextColored(Vec4(ui::color::TextSecondary), TR("The wiki lists no skills or drops for this name."));
            return;
        }
        const auto* me = GW::Agents::GetControlledCharacter();
        const uint32_t primary = me ? static_cast<uint32_t>(me->primary) : 0, secondary = me ? static_cast<uint32_t>(me->secondary) : 0;
        if (!page.skills_used.empty()) {
            ImGui::SeparatorText(TR("Skills (Signet of Capture)"));
            for (const auto& entry : page.skills_used) {
                const uint32_t id = skill_icons::IdByEnglishName(entry.name);
                const auto* skill = id ? GW::SkillbarMgr::GetSkillConstantData(static_cast<GW::Constants::SkillID>(id)) : nullptr;
                const bool elite = skill ? skill->IsElite() : entry.detail.find("elite") != std::string::npos;
                if (!skill) {
                    ImGui::BulletText("%s%s", entry.name.c_str(), elite ? " (elite)" : "");
                    continue;
                }
                const auto prof = static_cast<uint32_t>(skill->profession);
                const bool learnt = GW::SkillbarMgr::GetIsSkillLearnt(static_cast<GW::Constants::SkillID>(id));
                const bool yours = prof != 0 && (prof == primary || prof == secondary);
                const bool capturable = skill->IsPlayable() && prof != 0 && prof < 11;
                const ImU32 col = !capturable ? ui::color::TextMuted : yours && !learnt ? party_window::ProfessionColor(prof) : ui::color::TextSecondary;
                if (const ImTextureID icon = settings_.elite_skill_icons ? skill_icons::Icon(id) : ImTextureID{}) {
                    const float h = ImGui::GetTextLineHeight();
                    ImGui::Image(ImTextureRef(icon), ImVec2(h, h));
                    ImGui::SameLine();
                }
                else {
                    ImGui::Bullet();
                }
                ImGui::PushStyleColor(ImGuiCol_Text, col);
                if (elite) ImGui::PushFont(sdk::Host().font_bold, 0.0f);
                ImGui::TextUnformatted(entry.name.c_str());
                if (elite) ImGui::PopFont();
                ImGui::PopStyleColor();
                ImGui::SameLine();
                const std::string tag = !capturable ? "not capturable" : std::format("{}{}", kProfessionShort[prof], elite ? ", elite" : "");
                ImGui::TextColored(Vec4(ui::color::TextMuted), "(%s)", tag.c_str());
                if (learnt) {
                    ImGui::SameLine();
                    ImGui::TextColored(Vec4(ui::color::Success), "learnt");
                }
            }
            ImGui::TextColored(Vec4(ui::color::TextMuted), TR("Coloured: your profession and not learnt yet."));
        }
        if (!page.items_dropped.empty()) {
            ImGui::SeparatorText(TR("Drops"));
            for (const auto& entry : page.items_dropped) {
                const bool unique = entry.detail.find("unique") != std::string::npos;
                if (unique) ImGui::PushStyleColor(ImGuiCol_Text, kGreen);
                ImGui::BulletText("%s%s%s", entry.name.c_str(), entry.detail.empty() ? "" : " ", entry.detail.c_str());
                if (unique) ImGui::PopStyleColor();
            }
        }
    }

    // --- Your markers -----------------------------------------------------------------------------

public:
    // For easyQuest (world_markers).
    [[nodiscard]] const std::vector<RecordedSpawn>& PreSpawns() const { return settings_.pre_spawns; }
    [[nodiscard]] const std::vector<RecordedTrader>& Traders() const { return settings_.traders; }

    [[nodiscard]] std::vector<world_markers::Marker> OpenMarkers() const
    {
        std::vector<world_markers::Marker> out;
        for (const auto& m : settings_.markers) {
            if (!MarkerDone(m)) out.push_back({m.id, m.map_id, m.x, m.y, m.skill_id, m.boss, m.items});
        }
        return out;
    }

    void MarkReached(uint32_t id)
    {
        const auto it = std::ranges::find(settings_.markers, id, &CustomMarker::id);
        if (it == settings_.markers.end() || it->reached) return;
        it->reached = true;
        RequestSave();
        sdk::Toast(sdk::LogLevel::Info, TRF("Marker reached: {} ({})", MarkerTitle(*it), game_text::MapName(it->map_id)));
    }

private:
    // Reached, or an elite you have learnt by now (with no green items to get there).
    [[nodiscard]] static bool MarkerDone(const CustomMarker& m)
    {
        return m.reached || (m.skill_id && m.items.empty() && GW::SkillbarMgr::GetIsSkillLearnt(static_cast<GW::Constants::SkillID>(m.skill_id)));
    }

    [[nodiscard]] static std::string MarkerTitle(const CustomMarker& m)
    {
        if (m.skill_id) {
            const auto& skill = game_text::SkillName(m.skill_id);
            return "Elite: " + (skill.empty() ? std::string("skill") : skill);
        }
        if (!m.items.empty()) return m.items;
        if (!m.boss.empty()) return m.boss;
        return "Spot";
    }

    // Screen position -> world map coordinates.
    [[nodiscard]] ImVec2 ToWorld(ImVec2 s) const
    {
        const float vw = ctx_->bottom_right.x - ctx_->top_left.x, vh = ctx_->bottom_right.y - ctx_->top_left.y;
        return ImVec2(ctx_->top_left.x + (s.x - min_.x) / (max_.x - min_.x) * vw, ctx_->top_left.y + (s.y - min_.y) / (max_.y - min_.y) * vh);
    }

    // The area a world map point lies in: the smallest explorable area there, else an outpost or mission.
    [[nodiscard]] uint32_t AreaAt(ImVec2 w) const
    {
        uint32_t best = 0;
        int best_rank = INT_MAX;
        float best_size = 0;
        for (uint32_t id = 1; id < static_cast<uint32_t>(MapID::Count); ++id) {
            const auto* info = GW::Map::GetMapInfo(static_cast<MapID>(id));
            if (!info || static_cast<int>(info->continent) != continent_ || !info->name_id || info->GetIsPvP()) continue;
            ImVec2 a, b;
            if (!mg::WorldMapBounds(id, &a, &b) || w.x < a.x || w.y < a.y || w.x > b.x || w.y > b.y) continue;
            const int rank = IsArea(info) ? 0 : IsOutpost(info) || IsMission(info) ? 1 : 2;
            const float size = (b.x - a.x) * (b.y - a.y);
            if (rank < best_rank || (rank == best_rank && size < best_size)) {
                best = id;
                best_rank = rank;
                best_size = size;
            }
        }
        return best;
    }

    // Where a boss stands, for a marker: its spot, else its area's marker (dungeons), else the area's middle.
    [[nodiscard]] ImVec2 BossWorld(std::string_view boss, uint32_t map_id) const
    {
        ImVec2 w;
        if (BossPosition(boss, map_id, &w)) return w;
        if (const auto* info = GW::Map::GetMapInfo(static_cast<MapID>(map_id))) {
            if (const ImVec2 p = MarkerPoint(info); p.x != 0 || p.y != 0) return p;
        }
        ImVec2 a, b;
        if (mg::WorldMapBounds(map_id, &a, &b)) return ImVec2((a.x + b.x) / 2, (a.y + b.y) / 2);
        return {};
    }

    std::vector<CustomMarker>::iterator FindBossMarker(std::string_view boss, uint32_t map_id)
    {
        return std::ranges::find_if(settings_.markers, [&](const CustomMarker& m) { return !m.boss.empty() && m.boss == boss && m.map_id == map_id; });
    }

    void AddMarker(CustomMarker m)
    {
        if (!m.map_id || (m.x == 0 && m.y == 0)) {
            sdk::Toast(sdk::LogLevel::Warn, TR("No area there to set a marker in."));
            return;
        }
        m.id = settings_.next_marker_id++;
        sdk::Toast(sdk::LogLevel::Info, TRF("Marker {} set: {} ({})", settings_.markers.size() + 1, MarkerTitle(m), game_text::MapName(m.map_id)));
        settings_.markers.push_back(std::move(m));
        RequestSave();
    }

    void RemoveMarker(size_t index)
    {
        if (index >= settings_.markers.size()) return;
        sdk::Toast(sdk::LogLevel::Info, TR("Marker removed: ") + MarkerTitle(settings_.markers[index]));
        settings_.markers.erase(settings_.markers.begin() + static_cast<std::ptrdiff_t>(index));
        RequestSave();
    }

    // A marker on a boss, with its elite skill (`skill`, else its first one here) and its green items;
    // removed again when the boss already has one.
    void ToggleBossMarker(std::string_view boss, uint32_t map_id, ImVec2 world, uint32_t skill)
    {
        if (const auto it = FindBossMarker(boss, map_id); it != settings_.markers.end()) {
            RemoveMarker(static_cast<size_t>(it - settings_.markers.begin()));
            return;
        }
        CustomMarker m;
        m.map_id = map_id;
        m.x = world.x;
        m.y = world.y;
        m.boss = std::string(boss);
        if (!skill) {
            if (const auto elites = BossElites(boss, map_id); !elites.empty()) skill = static_cast<uint32_t>(elites.front()->skill_id);
        }
        m.skill_id = skill;
        for (const auto* item : BossGreenItems(boss, map_id)) {
            if (!m.items.empty()) m.items += ", ";
            m.items += item->name;
        }
        AddMarker(std::move(m));
    }

    void MarkerFromHit(const SearchHit& h)
    {
        if (!h.boss.empty()) {
            ToggleBossMarker(h.boss, h.map_id, h.world, h.skill_id);
            return;
        }
        CustomMarker m;
        m.map_id = h.map_id;
        m.x = h.world.x;
        m.y = h.world.y;
        m.items = h.item;
        AddMarker(std::move(m));
    }

    // Shift+click: on a marker removes it; on an elite or a green boss marks that boss; elsewhere marks the spot.
    void ClickMarker()
    {
        if (hovered_marker_ >= 0) {
            RemoveMarker(static_cast<size_t>(hovered_marker_));
            return;
        }
        if (hovered_boss_) {
            ToggleBossMarker(hovered_boss_->boss_name, static_cast<uint32_t>(hovered_boss_->map_id), hovered_boss_world_,
                             static_cast<uint32_t>(hovered_boss_->skill_id));
            return;
        }
        if (hovered_green_) {
            ToggleBossMarker(hovered_green_->boss, hovered_green_->map_id, BossWorld(hovered_green_->boss, hovered_green_->map_id), 0);
            return;
        }
        const ImVec2 w = ToWorld(ImGui::GetIO().MousePos);
        CustomMarker m;
        m.map_id = AreaAt(w);
        m.x = w.x;
        m.y = w.y;
        AddMarker(std::move(m));
    }

    // A pin per marker: its tip on the spot, its number in the head; the one easyQuest leads you to pulses.
    void DrawMarkers(ImDrawList* d)
    {
        ImFont* font = sdk::Host().font_bold;
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const float pulse = Pulse();
        for (size_t i = 0; i < settings_.markers.size(); ++i) {
            const auto& m = settings_.markers[i];
            if (!OnContinent(m.map_id)) continue;
            const ImVec2 tip = ToScreen(m.x, m.y);
            if (!Inside(tip)) continue;
            const bool next = m.id == g_next_marker && g_next_marker != 0;
            const bool hot = static_cast<int>(i) == hot_marker_row_;
            const bool done = MarkerDone(m);
            const ImU32 fill = done ? kMarkerDoneColor : next ? kMarkerNextColor : kMarkerColor;
            const float r = next || hot ? 9.0f + 2.0f * pulse : 8.0f;
            const ImVec2 head(tip.x, tip.y - r * 1.9f);
            if (next || hot) d->AddCircle(tip, 10.0f + 8.0f * pulse, WithAlpha(fill, 120 + static_cast<int>(100 * pulse)), 0, 2.0f);
            const ImVec2 l(head.x - r * 0.72f, head.y + r * 0.6f), rr(head.x + r * 0.72f, head.y + r * 0.6f);
            d->AddTriangleFilled(l, rr, tip, IM_COL32(0, 0, 0, 200));
            d->AddTriangleFilled(ImVec2(l.x + 1.5f, l.y), ImVec2(rr.x - 1.5f, rr.y), ImVec2(tip.x, tip.y - 2.0f), fill);
            d->AddCircleFilled(head, r + 1.5f, IM_COL32(0, 0, 0, 200));
            d->AddCircleFilled(head, r, fill);
            const std::string num = std::to_string(i + 1);
            const float fs = r * 1.4f;
            const ImVec2 ts = TextSize(font, fs, num.c_str());
            d->AddText(font, fs, ImVec2(head.x - ts.x / 2, head.y - ts.y / 2), IM_COL32(20, 20, 30, 255), num.c_str());
            if (!mouse_on_map_ || !(Near(mouse, head, r + 2) || Near(mouse, tip, 4))) continue;
            hovered_marker_ = static_cast<int>(i);
            hovered_boss_ = nullptr;
            hovered_green_.reset();
            std::string state = done ? (m.reached ? "Reached." : "Elite learnt.") : next ? "easyQuest leads you here now." : "";
            tooltip_ = std::format("Marker {}: {}\n{}{}{}{}{}\nShift+click: remove", i + 1, MarkerTitle(m), game_text::MapName(m.map_id),
                                   m.boss.empty() ? "" : "\nBoss: ", m.boss, m.skill_id && !m.items.empty() ? "\nGreen items: " + m.items : "",
                                   state.empty() ? "" : "\n" + state);
        }
    }

    // The table in the panel: number, area, elite skill and green items, and what is done.
    bool DrawMarkerTable()
    {
        auto& s = settings_;
        bool c = false;
        hot_marker_row_ = -1;
        ImGui::SetNextItemOpen(s.markers_table, ImGuiCond_Always);
        const bool open = ImGui::CollapsingHeader(TRF("My markers ({})###wm_markers", s.markers.size()).c_str());
        if (open != s.markers_table) {
            s.markers_table = open;
            c = true;
        }
        if (!open) return c;
        if (s.markers.empty()) {
            ImGui::TextDisabled(TR("Shift+click the map, an elite skill or a green item"));
            ImGui::TextDisabled(TR("to set a marker; easyQuest guides you there."));
            return c;
        }
        std::optional<size_t> remove;
        constexpr ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollY;
        const float rows = static_cast<float>(std::min<size_t>(s.markers.size(), 8) + 1);
        if (ImGui::BeginTable("##wm_marker_table", 4, flags, ImVec2(340.0f, rows * ImGui::GetFrameHeightWithSpacing() + 4.0f))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("#");
            ImGui::TableSetupColumn(TR("Region"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableSetupColumn(TR("Elite skill / item"), ImGuiTableColumnFlags_WidthStretch, 1.3f);
            ImGui::TableSetupColumn("");
            ImGui::TableHeadersRow();
            const float icon = ImGui::GetTextLineHeight();
            for (size_t i = 0; i < s.markers.size(); ++i) {
                auto& m = s.markers[i];
                const bool next = m.id == g_next_marker && g_next_marker != 0;
                const bool done = MarkerDone(m);
                ImGui::PushID(static_cast<int>(m.id));
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushStyleColor(ImGuiCol_Text, done ? ui::color::TextMuted : next ? kMarkerNextColor : kMarkerColor);
                ImGui::Selectable(std::format("{}{}", next ? "> " : "", i + 1).c_str(), next,
                                  ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap);
                ImGui::PopStyleColor();
                if (ImGui::IsItemHovered()) {
                    hot_marker_row_ = static_cast<int>(i);
                    if (!m.boss.empty()) ImGui::SetTooltip(TR("Boss: %s"), m.boss.c_str());
                }
                ImGui::TableNextColumn();
                ImGui::TextColored(Vec4(done || !OnContinent(m.map_id) ? ui::color::TextMuted : ui::color::Text), "%s", game_text::MapName(m.map_id).c_str());
                ImGui::TableNextColumn();
                if (m.skill_id) {
                    const auto* skill = GW::SkillbarMgr::GetSkillConstantData(static_cast<GW::Constants::SkillID>(m.skill_id));
                    if (const ImTextureID tex = skill ? gw_dat::Texture(skill->icon_file_id) : ImTextureID{}) {
                        ImGui::Image(ImTextureRef(tex), ImVec2(icon, icon));
                        ImGui::SameLine();
                    }
                    const uint32_t prof = skill ? static_cast<uint32_t>(skill->profession) : 0;
                    ImGui::TextColored(Vec4(done ? ui::color::TextMuted : party_window::ProfessionColor(prof)), "%s", game_text::SkillName(m.skill_id).c_str());
                }
                if (!m.items.empty()) ImGui::TextColored(Vec4(done ? ui::color::TextMuted : kGreen), "%s", m.items.c_str());
                if (!m.skill_id && m.items.empty()) ImGui::TextDisabled("%s", m.boss.empty() ? "-" : m.boss.c_str());
                ImGui::TableNextColumn();
                if (m.reached) {
                    if (ImGui::SmallButton("again")) {
                        m.reached = false;
                        c = true;
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Reached: guide me there again"));
                    ImGui::SameLine();
                }
                else if (done) {
                    ImGui::TextColored(Vec4(ui::color::Success), "learnt");
                    ImGui::SameLine();
                }
                if (ImGui::SmallButton("x")) remove = i;
                if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Remove this marker"));
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        if (remove) RemoveMarker(*remove);
        const bool any_done = std::ranges::any_of(s.markers, [](const CustomMarker& m) { return MarkerDone(m); });
        ImGui::BeginDisabled(!any_done);
        if (ImGui::SmallButton(TR("Remove reached"))) {
            std::erase_if(s.markers, [](const CustomMarker& m) { return MarkerDone(m); });
            c = true;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::SmallButton(TR("Remove all"))) ImGui::OpenPopup("##wm_remove_markers");
        if (ImGui::BeginPopup("##wm_remove_markers")) {
            ImGui::TextUnformatted(TR("Remove every marker?"));
            if (ImGui::Button(TR("Remove"))) {
                s.markers.clear();
                c = true;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button(TR("Cancel"))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        ImGui::TextDisabled(TR("nearest first"));
        return c;
    }

    // --- Search -----------------------------------------------------------------------------------

    void RunSearch()
    {
        search_hits_.clear();
        const std::string_view q = text::Trim(search_);
        if (q.size() < 2) return;
        auto add = [&](std::string label, uint32_t map_id, ImVec2 world, uint32_t skill = 0, std::string_view boss = {}, std::string_view item = {}) {
            if (search_hits_.size() < kMaxSearchHits && (world.x != 0 || world.y != 0)) {
                search_hits_.push_back({std::move(label), map_id, world, skill, std::string(boss), std::string(item)});
            }
        };
        auto area_point = [](uint32_t map_id) {
            const auto* info = GW::Map::GetMapInfo(static_cast<MapID>(map_id));
            return info ? MarkerPoint(info) : ImVec2{};
        };
        // Elite skills and their bosses.
        for (const auto& boss : world_map_data::elite_boss_locations) {
            const auto map_id = static_cast<uint32_t>(boss.map_id);
            const auto& skill = game_text::SkillName(static_cast<uint32_t>(boss.skill_id));
            if (!text::ContainsIgnoreCase(skill, q) && !text::ContainsIgnoreCase(boss.boss_name, q)) continue;
            const ImVec2 at = boss.coords.empty() ? area_point(map_id) : ImVec2(boss.coords.front().x, boss.coords.front().y);
            add(std::format("{} - {} ({})", skill.empty() ? "Elite" : skill, boss.boss_name, game_text::MapName(map_id)), map_id, at,
                static_cast<uint32_t>(boss.skill_id), boss.boss_name);
        }
        // Traders: by kind ("rune trader") or name.
        for (const auto& t : settings_.traders) {
            const auto kind = static_cast<traders::Kind>(t.kind);
            if (!text::ContainsIgnoreCase(traders::KindName(kind), q) && !text::ContainsIgnoreCase(t.name, q)) continue;
            ImVec2 o;
            if (!Origin(t.map_id, &o)) continue;
            add(std::format("{} - {} ({})", traders::KindName(kind), t.name, game_text::MapName(t.map_id)), t.map_id, GameToWorld(o, t.x, t.y), 0, {},
                std::format("{}: {}", traders::KindName(kind), t.name));
        }
        // Collectors: by name, trophy or reward.
        for (const auto& col : world_map_data::kCollectors) {
            if (!text::ContainsIgnoreCase(col.name, q) && !text::ContainsIgnoreCase(col.collects, q) && !text::ContainsIgnoreCase(col.rewards, q) &&
                !text::ContainsIgnoreCase(col.armor, q)) {
                continue;
            }
            ImVec2 w;
            uint32_t map_id = 0;
            bool approx = true;
            if (!CollectorPosition(col, &w, &map_id, &approx)) continue;
            add(std::format("{} - {} ({})", collectors::KindName(col), collectors::GameName(col.name), game_text::MapName(map_id)), map_id, w, 0, {},
                std::format("{}: {}", collectors::KindName(col), collectors::GameName(col.name)));
        }
        // Green items and who drops them.
        using namespace world_map_data;
        for (const auto& drop : kGreenDrops) {
            for (uint16_t i = 0; i < drop.item_count; ++i) {
                const auto& item = kGreenItems[drop.item_first + i];
                const bool item_match = text::ContainsIgnoreCase(item.name, q);
                for (uint16_t m = 0; m < drop.map_count; ++m) {
                    const auto map_id = static_cast<uint32_t>(kGreenDropMaps[drop.map_first + m]);
                    bool placed = false;
                    for (uint16_t b = 0; b < drop.boss_count && !drop.regular_foes; ++b) {
                        const std::string_view boss = kGreenBosses[kGreenDropBosses[drop.boss_first + b]];
                        if (!item_match && !text::ContainsIgnoreCase(boss, q)) continue;
                        ImVec2 w;
                        if (!BossPosition(boss, map_id, &w)) w = area_point(map_id);
                        add(std::format("{} - {} ({})", item.name, boss, game_text::MapName(map_id)), map_id, w, 0, boss, item.name);
                        placed = true;
                    }
                    if (item_match && !placed) {
                        add(std::format("{} - {} ({})", item.name, DropBosses(drop), game_text::MapName(map_id)), map_id, area_point(map_id), 0, {}, item.name);
                    }
                }
            }
        }
        // Areas and outposts.
        for (uint32_t id = 1; id < static_cast<uint32_t>(MapID::Count); ++id) {
            const auto* info = GW::Map::GetMapInfo(static_cast<MapID>(id));
            if (!info || !info->name_id || !info->GetIsOnWorldMap() || info->GetIsPvP()) continue;
            const auto& name = game_text::MapName(id);
            if (text::ContainsIgnoreCase(name, q)) add(name, id, MarkerPoint(info));
        }
    }

    void DrawSearchHits(ImDrawList* d)
    {
        if (search_hits_.empty()) return;
        const float pulse = Pulse();
        for (size_t i = 0; i < search_hits_.size(); ++i) {
            const auto& h = search_hits_[i];
            if (!OnContinent(h.map_id)) continue;
            const ImVec2 s = ToScreen(h.world);
            if (!Inside(s)) continue;
            const bool hot = static_cast<int>(i) == hovered_hit_;
            const float r = (hot ? 26.0f : 16.0f) + 4.0f * pulse;
            d->AddCircle(s, r + 1.5f, IM_COL32(0, 0, 0, 180), 0, 4.0f);
            d->AddCircle(s, r, hot ? IM_COL32(255, 255, 255, 255) : WithAlpha(ui::color::Accent, 150 + static_cast<int>(100 * pulse)), 0, 2.5f);
        }
    }

    // --- Panel ------------------------------------------------------------------------------------

    bool ProfessionFilter(uint32_t* mask)
    {
        bool c = false;
        for (int p = 1; p <= 10; ++p) {
            if (p > 1) ImGui::SameLine();
            bool on = (*mask >> p) & 1;
            ImGui::PushStyleColor(ImGuiCol_CheckMark, party_window::ProfessionColor(static_cast<uint32_t>(p)));
            if (ImGui::Checkbox(std::format("{}##prof{}", kProfessionShort[p], p).c_str(), &on)) {
                *mask ^= 1u << p;
                c = true;
            }
            ImGui::PopStyleColor();
        }
        return c;
    }

    void DrawPanel()
    {
        auto& s = settings_;
        ImGui::SetNextWindowPos(ImVec2(max_.x - 8, min_.y + 8), ImGuiCond_Always, ImVec2(1, 0));
        ImGui::SetNextWindowBgAlpha(0.9f);
        constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize |
                                           ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoCollapse;
        bool c = false;
        hovered_hit_ = -1;
        if (ImGui::Begin("##gwr_world_map_panel", nullptr, flags)) {
            ImGui::PushFont(sdk::Host().font_bold, 0.0f);
            ImGui::TextUnformatted(TR("World map"));
            ImGui::PopFont();
            ImGui::SameLine();
            if (ImGui::SmallButton(s.panel_open ? TR("Hide##wm") : TR("Layers##wm"))) {
                s.panel_open = !s.panel_open;
                c = true;
            }
            if (HasCarto() && carto_continent_ == continent_ && continent_progress_.total > 0) {
                ImGui::SameLine();
                ImGui::TextColored(Vec4(ui::color::TextSecondary), TR("explored %.1f%%"), continent_progress_.Fraction() * 100.0f);
            }
            DrawContinentPicker();
            if (s.panel_open) c |= DrawPanelBody();
            panel_min_ = ImGui::GetWindowPos();
            panel_max_ = ImVec2(panel_min_.x + ImGui::GetWindowSize().x, panel_min_.y + ImGui::GetWindowSize().y);
        }
        ImGui::End();
        if (c) RequestSave();
    }

    bool DrawPanelBody()
    {
        auto& s = settings_;
        bool c = false;
        ImGui::SeparatorText(TR("Exploration"));
        if (!HasCarto()) {
            ImGui::TextDisabled(TR("Not known yet (enter a map)."));
        }
        else if (carto_continent_ != continent_) {
            ImGui::TextDisabled(TR("The game only keeps it for the continent you are on."));
        }
        else {
            const float w = 260.0f;
            ImGui::ProgressBar(continent_progress_.Fraction(), ImVec2(w, 0),
                               TRF("Continent: {} / {} squares", continent_progress_.explored, continent_progress_.total).c_str());
            if (here_explorable_ && OnContinent(here_map_)) {
                const AreaCells& a = Area(here_map_);
                if (a.ready && a.progress.total) {
                    ImGui::ProgressBar(a.progress.Fraction(), ImVec2(w, 0),
                                       TRF("This area: {} / {}", a.progress.explored, a.progress.total).c_str());
                }
            }
            if (birds_eye_) ImGui::TextColored(Vec4(ui::color::Success), TR("Bird's Eye View: 3 rings per square"));
        }
        c |= ImGui::Checkbox(TR("Unexplored"), &s.show_fog);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Glitch only"), &s.show_glitch_only);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Uncoverable"), &s.show_uncoverable);
        c |= ImGui::Checkbox(TR("% per area"), &s.show_progress);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Squares to stand in"), &s.show_stand_squares);

        ImGui::SeparatorText(TR("Layers"));
        if (ImGui::BeginTable("##wm_layers", 2, ImGuiTableFlags_SizingFixedFit)) {
            auto cell = [&](const char* label, bool* v) {
                ImGui::TableNextColumn();
                c |= ImGui::Checkbox(label, v);
            };
            cell(TR("Elite skills"), &s.show_elites);
            cell(TR("Green items"), &s.show_greens);
            cell(TR("Mission paths"), &s.show_mission_paths);
            cell(TR("All area paths"), &s.show_area_paths);
            cell(TR("Quest givers"), &s.show_quest_givers);
            cell(TR("Traders"), &s.show_traders);
            cell(TR("Collectors"), &s.show_collectors);
            cell(TR("Quest objectives"), &s.show_quests);
            cell(TR("Path to quest"), &s.show_quest_route);
            cell(TR("Portals"), &s.show_portals);
            cell(TR("Mission routes"), &s.show_routes);
            cell(TR("Minimap lines"), &s.show_minimap_custom);
            cell(TR("My markers"), &s.show_markers);
            cell(TR("Outpost names"), &s.show_outpost_names);
            cell(TR("Area names"), &s.show_explorable_names);
            ImGui::EndTable();
        }
        if (s.show_greens) c |= ImGui::Checkbox(TR("Greens for my professions only"), &s.greens_my_professions);
        if (s.show_quests) c |= QuestColorEditors();
        if (s.show_traders) c |= TraderKindFilter(&s.trader_kinds);
        if (s.show_collectors) c |= CollectorFilter();
        HardModeCheckbox();
        if (s.show_elites) {
            ImGui::TextDisabled(TR("Elites:"));
            ImGui::SameLine();
            c |= ProfessionFilter(&s.elite_professions);
            c |= ImGui::Checkbox(TR("Only elites not unlocked on account"), &s.only_locked_elites);
        }

        if (s.show_markers) c |= DrawMarkerTable();

        ImGui::SeparatorText(TR("Search"));
        const auto now = Clock::now();
        if (ui::SearchBox("##wm_search", &search_, TR("Skill, boss, green item or area"), 300.0f) || (!search_.empty() && now - searched_at_ > std::chrono::seconds(1))) {
            RunSearch();  // again every second: names are decoded by the game asynchronously
            searched_at_ = now;
        }
        if (!search_hits_.empty()) {
            const int shown = static_cast<int>(std::min<size_t>(search_hits_.size(), 14));
            for (int i = 0; i < shown; ++i) {
                const auto& h = search_hits_[static_cast<size_t>(i)];
                const bool here = OnContinent(h.map_id);
                ImGui::PushStyleColor(ImGuiCol_Text, here ? ui::color::Text : ui::color::TextMuted);
                const bool clicked = ImGui::Selectable(std::format("{}##hit{}", h.label, i).c_str(), false, 0, ImVec2(300.0f, 0));
                ImGui::PopStyleColor();
                if (ImGui::IsItemHovered()) {
                    hovered_hit_ = i;
                    ImGui::SetTooltip(TR("%sClick: set a marker here (easyQuest guides you)"), here ? "" : TR("On another continent.\n"));
                }
                if (clicked) MarkerFromHit(h);
            }
            if (search_hits_.size() > static_cast<size_t>(shown)) ImGui::TextDisabled(TR("... and %zu more (all marked on the map)"), search_hits_.size() - shown);
        }
        else if (text::Trim(search_).size() >= 2) {
            ImGui::TextDisabled(TR("Nothing found."));
        }
        if (const size_t pending = map_files::Pending()) ImGui::TextDisabled(TR("Reading %zu maps from Gw.dat..."), pending);
        return c;
    }

    wiki_cache::Cache wiki_;
    const world_map_data::EliteBossLocation* hovered_boss_ = nullptr;
    std::optional<HoveredGreen> hovered_green_;
    struct HoveredCollector {
        const world_map_data::Collector* c;
        uint32_t map_id;
        bool approx;
    };
    std::optional<HoveredCollector> hovered_collector_;
    std::vector<MenuCollector> hovered_collectors_;  // under the mouse: one bag, or an area's bag
    // The boss the wiki link menu was opened on.
    struct WikiMenu {
        std::string boss;
        uint32_t map_id = 0;
        std::vector<RecordedTrader> traders;     // a trader menu instead: the traders under the mouse
        std::vector<MenuCollector> collectors;  // a collector menu instead: the collectors under the mouse
        std::string giver_page;                 // a quest giver menu instead: its wiki page
    } menu_;
    std::optional<WikiMenu> hovered_giver_;
    std::vector<RecordedTrader> hovered_traders_;
    // Kamadan trader prices (worker thread -> render thread).
    std::thread quote_thread_;
    std::mutex quote_mutex_;
    world_overlay::TraderQuoteTable quotes_;
    std::string quote_error_;
    std::atomic<bool> fetching_quotes_ = false;
    std::atomic<bool> quotes_failed_ = false;
    Clock::time_point quotes_requested_{};
    Clock::time_point quotes_at_{};
    std::string quote_filter_;
    std::optional<WikiMenu> menu_target_;   // under the mouse in the last frame
    std::optional<WikiMenu> menu_request_;  // right-clicked (WndProc), opened in the next Draw
    bool eat_right_up_ = false;
    // Markers.
    ImVec2 hovered_boss_world_{};   // where the hovered elite icon is drawn
    int hovered_marker_ = -1;       // index into settings_.markers under the mouse
    int hot_marker_row_ = -1;       // the table row under the mouse
    bool markers_clickable_ = false;
    bool marker_click_ = false;     // Shift+click caught in WndProc, handled in the next Draw
    bool eat_left_up_ = false;
    static constexpr const char* kWikiMenuId = "##world_map_wiki_links";

    // Game thread.
    uint32_t recorded_map_ = 0;
    bool record_pending_ = false;
    Clock::time_point last_snapshot_{};
    // Game thread -> render thread.
    std::mutex recorded_mutex_;
    std::optional<KnownMap> recorded_;
    std::mutex snapshot_mutex_;
    std::optional<Snapshot> snapshot_;
    GW::HookEntry chest_entry_;
    uint32_t chest_agent_ = 0;  // game thread
    Clock::time_point chest_since_{};
    std::mutex chest_mutex_;
    std::vector<ChestEvent> chest_events_;

    // Render thread: the last snapshot.
    uint64_t serial_ = 0;
    carto::Bits bits_;
    int carto_continent_ = -1;
    bool birds_eye_ = false;
    uint32_t here_map_ = 0;
    bool here_explorable_ = false;
    std::string character_;
    std::string options_owner_;  // the character whose options are in settings_ right now

    // Exploration caches.
    uint64_t fog_serial_ = ~0ull;
    std::vector<carto::Run> fog_[3];
    carto::Progress continent_progress_;
    std::unordered_map<uint32_t, AreaCells> area_cells_;
    mutable std::unordered_map<uint32_t, std::optional<carto::ImageFit>> wiki_fits_;  // map id -> wiki picture placement
    uint32_t stand_map_ = 0;
    std::vector<terrain::Trap> stand_traps_;
    std::vector<carto::Cell> stand_cells_;
    std::vector<int> stand_reveals_;
    uint64_t stand_serial_ = ~0ull;
    carto::Cell stand_target_{INT_MIN, INT_MIN};
    pathing::Vec2 stand_from_;
    Clock::time_point stand_search_at_{};
    std::future<pathing::Path> stand_search_;
    uint32_t stand_search_map_ = 0;
    std::vector<pathing::Vec2> stand_path_;

    std::vector<PortalMarker> portal_markers_;
    bool portals_dirty_ = true;

    std::string search_;
    std::vector<SearchHit> search_hits_;
    Clock::time_point searched_at_{};
    int hovered_hit_ = -1;

    GW::MemoryPatcher outposts_patch_;
    GW::MemoryPatcher carto_patch_;
    GW::MemoryPatcher continent_patch_;
    uintptr_t continent_patch_addr_ = 0;
    std::array<GW::MemoryPatcher, 3> foreign_fog_patches_;  // see FindContinentPatch
    bool foreign_fog_off_ = false;
    int view_continent_ = -1;  // continent picked in the panel, -1 while the map shows where you are
    uint32_t view_map_ = 0;    // the map you were on when it was picked
    std::array<GW::MemoryPatcher, std::size(kShipIcons) + std::size(kAsuraGateIcons)> travel_icon_patches_;
    bool travel_icons_hidden_ = false;
    bool initialized_ = false;
    bool revealed_ = false;
    bool realm_map_applied_ = false;  // the texture mod state last applied (false while it is off)
    GW::WorldMapContext* ctx_ = nullptr;
    int continent_ = -1;
    ImVec2 min_{}, max_{};
    ImVec2 panel_min_{}, panel_max_{};
    bool mouse_on_map_ = false;
    std::string tooltip_;
    std::optional<HoveredPreGiver> hovered_pre_giver_;
    std::optional<HoveredPreSpawn> hovered_pre_spawn_;
    std::set<uint32_t> pre_spawn_seen_;  // agents of the current area already looked at
    uint32_t pre_spawn_map_ = 0;
    std::optional<HoveredTrainer> hovered_trainer_;
    std::map<std::string, bool> pre_log_;  // pre-Searing quests in the log -> finished
    uint32_t pre_log_map_ = 0;
    std::string pre_log_character_;
    std::set<std::string> pre_done_cache_, pre_in_log_cache_;
};

}

sdk::IModule* CreateWorldMap()
{
    return new WorldMap();
}

namespace enemy_spawns {

std::vector<Spot> Seen()
{
    std::vector<Spot> out;
    if (!g_world_map) return out;
    for (const auto& sp : g_world_map->PreSpawns()) out.push_back({sp.name, sp.map_id, sp.level});
    return out;
}

}

namespace skill_trainers {

std::vector<Trainer> Seen()
{
    std::vector<Trainer> out;
    if (!g_world_map) return out;
    for (const auto& t : g_world_map->Traders()) {
        if (t.kind == static_cast<uint32_t>(traders::Kind::SkillTrainer)) out.push_back({t.map_id, t.name});
    }
    return out;
}

}

namespace world_markers {

bool Available()
{
    return g_world_map != nullptr;
}

std::vector<Marker> Open()
{
    return g_world_map ? g_world_map->OpenMarkers() : std::vector<Marker>{};
}

void SetReached(uint32_t id)
{
    if (g_world_map) g_world_map->MarkReached(id);
}

void SetNext(uint32_t id)
{
    g_next_marker = id;
}

}

}
