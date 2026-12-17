// Port of GWToolbox++ TravelWindow (MIT): searchable outpost list, district choice,
// favourite buttons, retry when the district is full, Zaishen quest buttons, the passage
// scrolls to Urgoz's Warren and the Deep, the nearest outpost and the /tp chat command.
#include "BuiltinModules.h"
#include "DailyQuestsData.h"
#include "DailyRotation.h"
#include "TravelApi.h"
#include "game/GameText.h"
#include "game/MapAdjacency.h"
#include "game/MapGeometry.h"

#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Constants/Maps.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Item.h>
#include <GWCA/GameEntities/Map.h>
#include <GWCA/GameEntities/Quest.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/ChatMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/ItemMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/QuestMgr.h>
#include <GWCA/Managers/UIMgr.h>
#include <GWCA/Utilities/Hooker.h>
#include <GWCA/Utilities/Scanner.h>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <ctime>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace travel_impl {

using MapID = GW::Constants::MapID;
using District = GW::Constants::District;

struct Destination {
    uint32_t map_id = 0;
    int district = 0;  // index into kDistricts
};

struct TravelSettings {
    int district = 0;  // index into kDistricts, chosen in the window and used by /tp
    bool close_on_travel = false;
    bool retry_when_full = true;
    bool show_zaishen_buttons = true;
    bool show_scroll_buttons = true;
    bool show_nearest_button = true;
    bool quest_double_click = true;  // double click a quest in the quest log: travel to the nearest outpost
    uint32_t last_outpost = 0;       // outpost you were in most recently (for /tp last)
    uint32_t prev_outpost = 0;       // the outpost before that
    std::vector<Destination> favorites = {
        {static_cast<uint32_t>(MapID::Temple_of_the_Ages)},       {static_cast<uint32_t>(MapID::Domain_of_Anguish)},
        {static_cast<uint32_t>(MapID::Kamadan_Jewel_of_Istan_outpost)}, {static_cast<uint32_t>(MapID::Embark_Beach)},
        {static_cast<uint32_t>(MapID::Vloxs_Falls)},              {static_cast<uint32_t>(MapID::Gadds_Encampment_outpost)},
        {static_cast<uint32_t>(MapID::Great_Temple_of_Balthazar_outpost)}, {static_cast<uint32_t>(MapID::Lions_Arch_outpost)},
    };
    std::map<std::string, Destination> aliases = {
        {"toa", {static_cast<uint32_t>(MapID::Temple_of_the_Ages)}},
        {"doa", {static_cast<uint32_t>(MapID::Domain_of_Anguish)}},
        {"eee", {static_cast<uint32_t>(MapID::Embark_Beach), 4}},
        {"gtob", {static_cast<uint32_t>(MapID::Great_Temple_of_Balthazar_outpost)}},
        {"la", {static_cast<uint32_t>(MapID::Lions_Arch_outpost)}},
        {"eotn", {static_cast<uint32_t>(MapID::Eye_of_the_North_outpost)}},
        {"kc", {static_cast<uint32_t>(MapID::Kaineng_Center_outpost)}},
        {"kama", {static_cast<uint32_t>(MapID::Kamadan_Jewel_of_Istan_outpost)}},
        {"eb", {static_cast<uint32_t>(MapID::Embark_Beach)}},
    };
};

struct DistrictDef {
    const char* label;
    District district;
    int number;
    const char* shorthand;
};

constexpr std::array kDistricts = {
    DistrictDef{"Current district", District::Current, 0, ""},
    DistrictDef{"International", District::International, 0, "int"},
    DistrictDef{"American", District::American, 0, "ae"},
    DistrictDef{"American district 1", District::American, 1, "ae1"},
    DistrictDef{"Europe English", District::EuropeEnglish, 0, "ee"},
    DistrictDef{"Europe French", District::EuropeFrench, 0, "fr"},
    DistrictDef{"Europe German", District::EuropeGerman, 0, "de"},
    DistrictDef{"Europe Italian", District::EuropeItalian, 0, "it"},
    DistrictDef{"Europe Spanish", District::EuropeSpanish, 0, "es"},
    DistrictDef{"Europe Polish", District::EuropePolish, 0, "pl"},
    DistrictDef{"Europe Russian", District::EuropeRussian, 0, "ru"},
    DistrictDef{"Asia Korean", District::AsiaKorean, 0, "kr"},
    DistrictDef{"Asia Chinese", District::AsiaChinese, 0, "cn"},
    DistrictDef{"Asia Japanese", District::AsiaJapanese, 0, "jp"},
};

bool IsOutpost(MapID id)
{
    const auto* info = GW::Map::GetMapInfo(id);
    if (!info || !info->name_id) return false;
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

bool IsPreSearing(MapID id)
{
    const auto* info = GW::Map::GetMapInfo(id);
    return info && info->region == GW::Region_Presearing;
}

// Elite areas only reachable with a passage scroll (GWToolbox ScrollToOutpost).
constexpr uint32_t kDeepScroll = 22279;   // Passage Scroll to the Deep
constexpr uint32_t kUrgozScroll = 3256;   // Passage Scroll to Urgoz's Warren

bool NeedsScroll(MapID id)
{
    return id == MapID::The_Deep || id == MapID::Urgozs_Warren;
}

// An outpost you can travel to directly and that sits on the world map.
bool IsTravelTarget(MapID id)
{
    if (!IsOutpost(id) || NeedsScroll(id) || !GW::Map::GetIsMapUnlocked(id)) return false;
    const auto* info = GW::Map::GetMapInfo(id);
    return info && info->GetIsOnWorldMap();
}

bool MapLabelPos(const GW::AreaInfo* map, float* x, float* y)
{
    if (!map) return false;
    *x = static_cast<float>(map->x);
    *y = static_cast<float>(map->y);
    if (*x == 0.0f) {
        *x = static_cast<float>(map->icon_start_x + (map->icon_end_x - map->icon_start_x) / 2);
        *y = static_cast<float>(map->icon_start_y + (map->icon_end_y - map->icon_start_y) / 2);
    }
    if (*x == 0.0f) {
        *x = static_cast<float>(map->icon_start_x_dupe + (map->icon_end_x_dupe - map->icon_start_x_dupe) / 2);
        *y = static_cast<float>(map->icon_start_y_dupe + (map->icon_end_y_dupe - map->icon_start_y_dupe) / 2);
    }
    return *x != 0.0f;
}

float Distance(float ax, float ay, float bx, float by)
{
    return std::hypot(ax - bx, ay - by);
}

// Closest unlocked outpost on the same continent and campaign to a world map position.
MapID NearestOutpostToWorldPos(const GW::AreaInfo* origin, float wx, float wy)
{
    if (!origin) return MapID::None;
    float best_dist = std::numeric_limits<float>::max();
    auto best = MapID::None;
    for (uint32_t i = 1; i < static_cast<uint32_t>(MapID::Count); ++i) {
        const auto id = static_cast<MapID>(i);
        if (!IsTravelTarget(id)) continue;
        const auto* info = GW::Map::GetMapInfo(id);
        if (!info || info->continent != origin->continent || info->campaign != origin->campaign) continue;
        float x, y;
        if (!MapLabelPos(info, &x, &y)) continue;
        if (const float d = Distance(wx, wy, x, y); d < best_dist) {
            best_dist = d;
            best = id;
        }
    }
    return best;
}

MapID NearestOutpostToPlayer()
{
    const auto* me = GW::Agents::GetControlledCharacter();
    ImVec2 world;
    if (!me || !map_geometry::GamePosToWorldMap(me->pos.x, me->pos.y, &world)) return MapID::None;
    return NearestOutpostToWorldPos(GW::Map::GetMapInfo(GW::Map::GetMapID()), world.x, world.y);
}

// Where a quest in your log takes place: its destination, else (quests that end where they
// began) the map it came from. None if the quest is not in your log.
MapID QuestTarget(uint32_t quest_id)
{
    const auto* q = GW::QuestMgr::GetQuest(static_cast<GW::Constants::QuestID>(quest_id));
    if (!q) return MapID::None;
    for (const auto map : {q->map_to, q->map_from}) {
        if (map != MapID::None && map < MapID::Count) return map;
    }
    return MapID::None;
}

// GWToolbox GetNearestOutpost: fewest map borders away, then the larger party size, then
// world map distance; maps not linked by borders fall back to world map distance.
MapID NearestOutpost(MapID map_to)
{
    if (IsTravelTarget(map_to)) return map_to;
    const auto count = static_cast<size_t>(MapID::Count);
    if (static_cast<size_t>(map_to) >= count) return MapID::None;
    std::vector<MapID> queue{map_to};
    std::vector<uint32_t> depth(count, UINT32_MAX);
    depth[static_cast<size_t>(map_to)] = 0;
    const auto* origin = GW::Map::GetMapInfo(map_to);
    float ox = 0, oy = 0;
    const bool has_origin = MapLabelPos(origin, &ox, &oy);

    auto best = MapID::None;
    uint32_t best_depth = UINT32_MAX;
    uint32_t best_party = 0;
    float best_dist = std::numeric_limits<float>::max();
    for (size_t head = 0; head < queue.size(); ++head) {
        const auto current = queue[head];
        const auto d = depth[static_cast<size_t>(current)];
        if (best != MapID::None && d > best_depth) break;
        if (current != map_to && IsTravelTarget(current)) {
            const auto* info = GW::Map::GetMapInfo(current);
            const uint32_t party = info ? info->max_party_size : 0;
            float dist = std::numeric_limits<float>::max();
            float x, y;
            if (has_origin && info && info->continent == origin->continent && MapLabelPos(info, &x, &y)) dist = Distance(ox, oy, x, y);
            if (best == MapID::None || (d == best_depth && (party > best_party || (party == best_party && dist < best_dist)))) {
                best = current;
                best_depth = d;
                best_party = party;
                best_dist = dist;
            }
        }
        for (const auto next : MapAdjacency::GetNeighbors(current)) {
            const auto idx = static_cast<size_t>(next);
            if (idx < count && depth[idx] == UINT32_MAX) {
                depth[idx] = d + 1;
                queue.push_back(next);
            }
        }
    }
    if (best != MapID::None) return best;
    return has_origin ? NearestOutpostToWorldPos(origin, ox, oy) : MapID::None;
}

// Today's Zaishen quest of a kind, in the order of travel_api::Zaishen.
const daily::Entry& TodaysZaishen(travel_api::Zaishen kind)
{
    using namespace daily;
    const auto t = std::time(nullptr);
    switch (kind) {
    case travel_api::Zaishen::Mission: return kZaishenMission[Index(t, kZaishenMissionEpoch, kDay, std::size(kZaishenMission))];
    case travel_api::Zaishen::Bounty: return kZaishenBounty[Index(t, kZaishenBountyEpoch, kDay, std::size(kZaishenBounty))];
    case travel_api::Zaishen::Combat: return kZaishenCombat[Index(t, kZaishenCombatEpoch, kDay, std::size(kZaishenCombat))];
    case travel_api::Zaishen::Vanquish: break;
    }
    return kZaishenVanquish[Index(t, kZaishenVanquishEpoch, kDay, std::size(kZaishenVanquish))];
}

std::string ZaishenName(const daily::Entry& e)
{
    if (e.name && *e.name) {
        if (static_cast<unsigned>(e.name[0]) >= 0x100) return game_text::Decode(e.name);
        return text::Narrow(e.name);
    }
    return game_text::MapName(static_cast<uint32_t>(e.map));
}

class Travel;
Travel* g_travel = nullptr;

// GWToolbox QuestModule: double click on a quest in the game's quest log. Every list control
// (CtlFrameList) shares one UI callback; the hook keeps the clicks on rows of the "Quest" frame.
// A row's child offset is 0x8000xxxx with the quest id in the low word. The game does not tell
// us about a second click on the active quest (kSendSetActiveQuest only comes when it changes),
// so the double click has to be caught here.
GW::UI::UIInteractionCallback g_quest_row_func = nullptr;
GW::UI::UIInteractionCallback g_quest_row_ret = nullptr;
std::atomic<uint32_t> g_quest_travel{0};  // quest double clicked in the log, handled in Update
uint32_t g_last_row_quest = 0;
DWORD g_last_row_click = 0;

bool InQuestLog(uint32_t frame_id)
{
    GW::UI::Frame* const quest_log = GW::UI::GetFrameByLabel(L"Quest");
    if (!quest_log) return false;
    for (auto* f = GW::UI::GetFrameById(frame_id); f; f = GW::UI::GetParentFrame(f)) {
        if (f == quest_log) return true;
    }
    return false;
}

void __cdecl OnQuestLogRow(GW::UI::InteractionMessage* message, void* wparam, void* lparam)
{
    GW::Hook::EnterHook();
    g_quest_row_ret(message, wparam, lparam);
    if (message && wparam && message->message_id == GW::UI::UIMessage::kMouseClick2) {
        const auto* packet = static_cast<const GW::UI::UIPacket::kMouseAction*>(wparam);
        if (packet->current_state == GW::UI::UIPacket::ActionState::MouseClick && (packet->child_offset_id & 0xffff0000) == 0x80000000 &&
            InQuestLog(message->frame_id)) {
            const uint32_t quest_id = packet->child_offset_id & 0xffff;
            const DWORD now = GetTickCount();
            if (quest_id && quest_id == g_last_row_quest && now - g_last_row_click <= GetDoubleClickTime()) {
                g_quest_travel = quest_id;
                g_last_row_quest = 0;
            }
            else {
                g_last_row_quest = quest_id;
                g_last_row_click = now;
            }
        }
    }
    GW::Hook::LeaveHook();
}

class Travel final : public sdk::ModuleBase<TravelSettings> {
public:
    Travel() : ModuleBase("travel") {}

    void __cdecl Initialize() override
    {
        g_travel = this;
        GW::Chat::CreateCommand(&chat_entry_, L"tp", OnChatCommand);
        GW::Chat::CreateCommand(&chat_entry_, L"travel", OnChatCommand);
        for (const auto msg : {GW::UI::UIMessage::kErrorMessage, GW::UI::UIMessage::kMapChange}) {
            GW::UI::RegisterUIMessageCallback(&ui_entry_, msg, [this](GW::HookStatus* status, GW::UI::UIMessage id, void* wparam, void*) {
                OnUIMessage(status, id, wparam);
            }, 0x100);
        }
        InstallQuestLogHook();
    }

    void __cdecl Terminate() override
    {
        GW::Chat::DeleteCommand(&chat_entry_);
        GW::UI::RemoveUIMessageCallback(&ui_entry_);
        RemoveQuestLogHook();
        g_travel = nullptr;
    }

    void __cdecl Update(float) override
    {
        if (retry_at_ && std::chrono::steady_clock::now() >= *retry_at_) {
            retry_at_.reset();
            SendTravel(pending_);
        }
        if (const uint32_t quest_id = g_quest_travel.exchange(0)) TravelToQuest(quest_id, 0);
        TrackOutpost();
        UpdateScroll();
    }

    // Remembers the outposts you were in, so /tp last can bring you back.
    void TrackOutpost()
    {
        if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Outpost || !GW::Map::GetIsMapLoaded()) return;
        const auto here = static_cast<uint32_t>(GW::Map::GetMapID());
        if (!here || here == settings_.last_outpost) return;
        settings_.prev_outpost = settings_.last_outpost;
        settings_.last_outpost = here;
        RequestSave();
    }

    // /tp last: in an explorable area the outpost you came from, in an outpost the one before it.
    void TravelToLastOutpost()
    {
        const bool in_outpost = GW::Map::GetInstanceType() == GW::Constants::InstanceType::Outpost;
        const uint32_t target = in_outpost ? settings_.prev_outpost : settings_.last_outpost;
        if (!target) {
            sdk::Toast(sdk::LogLevel::Warn, TR("No previous outpost known yet"));
            return;
        }
        TravelTo({target, settings_.district});
    }

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible) return;
        ImGui::SetNextWindowSize(ImVec2(320, 0), ImGuiCond_FirstUseEver);
        if (!ImGui::Begin(TR("Travel##gwr"), visible)) {
            ImGui::End();
            return;
        }
        BuildList();
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::Combo("##district", &settings_.district, [](void*, int i) { return kDistricts[static_cast<size_t>(i)].label; },
                         nullptr, static_cast<int>(kDistricts.size()))) {
            RequestSave();
        }
        ui::SearchBox("##travel_search", &search_, TR("Search outpost..."), ImGui::GetContentRegionAvail().x);
        if (!search_.empty()) {
            ImGui::BeginChild("##results", ImVec2(0, ImGui::GetTextLineHeightWithSpacing() * 8), ImGuiChildFlags_Borders);
            for (const auto id : Matches(search_, 40)) {
                const auto& name = game_text::MapName(static_cast<uint32_t>(id));
                const bool unlocked = GW::Map::GetIsMapUnlocked(id);
                if (!unlocked) ImGui::PushStyleColor(ImGuiCol_Text, ui::color::TextMuted);
                if (ImGui::Selectable(std::format("{}##{}", name, static_cast<uint32_t>(id)).c_str())) {
                    TravelTo({static_cast<uint32_t>(id), settings_.district});
                    search_.clear();
                }
                if (!unlocked) ImGui::PopStyleColor();
                if (ImGui::BeginPopupContextItem()) {
                    if (ImGui::MenuItem(TR("Add to favourites"))) {
                        settings_.favorites.push_back({static_cast<uint32_t>(id), 0});
                        RequestSave();
                    }
                    ImGui::EndPopup();
                }
            }
            ImGui::EndChild();
        }

        const float w = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2;
        int remove = -1;
        for (size_t i = 0; i < settings_.favorites.size(); ++i) {
            const auto& fav = settings_.favorites[i];
            if (i % 2) ImGui::SameLine();
            auto name = game_text::MapName(fav.map_id);
            if (name.empty() || name == " ") name = std::format("Map {}", fav.map_id);
            if (fav.district > 0) name += std::format(" ({})", kDistricts[static_cast<size_t>(fav.district)].shorthand);
            const bool clicked = ImGui::Button(std::format("{}##fav{}", name, i).c_str(), ImVec2(w, 0));
            const ImVec2 bmin = ImGui::GetItemRectMin(), bmax = ImGui::GetItemRectMax();
            const float xs = bmax.y - bmin.y;
            const ImVec2 xmin(bmax.x - xs, bmin.y);
            const bool x_hover = ImGui::IsItemHovered() && ImGui::IsMouseHoveringRect(xmin, bmax);
            auto* dl = ImGui::GetWindowDrawList();
            const char* glyph = "x";
            const ImVec2 ts = ImGui::CalcTextSize(glyph);
            dl->AddText(ImVec2(xmin.x + (xs - ts.x) * 0.5f, bmin.y + (xs - ts.y) * 0.5f),
                        x_hover ? IM_COL32(255, 90, 90, 255) : IM_COL32(255, 255, 255, 110), glyph);
            if (x_hover) {
                ImGui::SetTooltip("%s", TR("Remove"));
                if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) confirm_remove_ = static_cast<int>(i);
            } else if (clicked) {
                TravelTo({fav.map_id, fav.district > 0 ? fav.district : settings_.district});
            }
            if (ImGui::BeginPopupContextItem()) {
                if (ImGui::MenuItem(TR("Remove"))) remove = static_cast<int>(i);
                ImGui::EndPopup();
            }
        }
        if (confirm_remove_ >= 0) {
            ImGui::OpenPopup("##confirm_fav_remove");
            if (static_cast<size_t>(confirm_remove_) >= settings_.favorites.size()) confirm_remove_ = -1;
        }
        if (ImGui::BeginPopupModal("##confirm_fav_remove", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
            const size_t idx = static_cast<size_t>(confirm_remove_ < 0 ? 0 : confirm_remove_);
            if (confirm_remove_ < 0 || idx >= settings_.favorites.size()) {
                ImGui::CloseCurrentPopup();
            } else {
                auto n = game_text::MapName(settings_.favorites[idx].map_id);
                if (n.empty() || n == " ") n = std::format("Map {}", settings_.favorites[idx].map_id);
                ImGui::TextUnformatted(TRF("Remove \"{}\" from favourites?", n).c_str());
                if (ImGui::Button(TR("Remove"), ImVec2(100, 0))) {
                    remove = confirm_remove_;
                    confirm_remove_ = -1;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if (ImGui::Button(TR("Cancel"), ImVec2(100, 0))) {
                    confirm_remove_ = -1;
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::EndPopup();
        }
        if (remove >= 0) {
            settings_.favorites.erase(settings_.favorites.begin() + remove);
            RequestSave();
        }
        const bool pre = IsPreSearing(GW::Map::GetMapID());
        if (settings_.show_scroll_buttons && !pre) {
            if (ImGui::Button(TR("Urgoz's Warren##scroll"), ImVec2(w, 0))) TravelTo({static_cast<uint32_t>(MapID::Urgozs_Warren), settings_.district});
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Goes to Embark Beach (or House zu Heltzer) and uses a Passage Scroll from your bags or storage."));
            ImGui::SameLine();
            if (ImGui::Button(TR("The Deep##scroll"), ImVec2(w, 0))) TravelTo({static_cast<uint32_t>(MapID::The_Deep), settings_.district});
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Goes to Embark Beach (or Cavalon) and uses a Passage Scroll from your bags or storage."));
        }
        if (settings_.show_zaishen_buttons && !pre) {
            constexpr std::array<std::pair<const char*, travel_api::Zaishen>, 4> kButtons = {{
                {"Zaishen Bounty", travel_api::Zaishen::Bounty},
                {"Zaishen Mission", travel_api::Zaishen::Mission},
                {"Zaishen Vanquish", travel_api::Zaishen::Vanquish},
                {"Zaishen Combat", travel_api::Zaishen::Combat},
            }};
            for (size_t i = 0; i < kButtons.size(); ++i) {
                if (i % 2) ImGui::SameLine();
                if (ImGui::Button(kButtons[i].first, ImVec2(w, 0))) TravelZaishen(kButtons[i].second);
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip(TR("Today: %s\nNot in your quest log yet: to the quest giver.\nAlready taken: to the nearest outpost."),
                                      ZaishenName(TodaysZaishen(kButtons[i].second)).c_str());
                }
            }
        }
        if (settings_.show_nearest_button && GW::Map::GetInstanceType() == GW::Constants::InstanceType::Explorable && ImGui::Button(TR("Nearest outpost"), ImVec2(-FLT_MIN, 0))) {
            TravelNearestToPlayer();
        }
        if (scroll_ && ImGui::Button(TRF("Stop scrolling to {}", game_text::MapName(static_cast<uint32_t>(scroll_->target))).c_str())) scroll_.reset();
        if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Outpost && ImGui::SmallButton(TR("+ Current outpost as favourite"))) {
            settings_.favorites.push_back({static_cast<uint32_t>(GW::Map::GetMapID()), 0});
            RequestSave();
        }
        if (pending_.map_id && retrying_) {
            if (ImGui::Button(TRF("Stop retrying {}", game_text::MapName(pending_.map_id)).c_str())) StopRetry();
        }
        ImGui::TextDisabled(TR("Right click: add/remove favourites · /tp <name|alias> [ae|ee|de|...] · /tp outpost|last|zm|zb|zv|zc|stop"));
        ImGui::End();
        if (close_requested_) {
            *visible = false;
            close_requested_ = false;
        }
    }

    void __cdecl DrawSettings() override
    {
        bool c = false;
        c |= ImGui::Checkbox(TR("Close the window after travelling"), &settings_.close_on_travel);
        c |= ui::CheckboxHelp(TR("Retry when the district is full"), &settings_.retry_when_full, TR("Keeps trying every second until it works or you press Stop."));
        c |= ImGui::Checkbox(TR("Show Zaishen quest buttons"), &settings_.show_zaishen_buttons);
        c |= ui::CheckboxHelp(TR("Show Urgoz's Warren and The Deep buttons"), &settings_.show_scroll_buttons,
                              TR("Travels to Embark Beach and uses the passage scroll from your bags or Xunlai storage."));
        c |= ImGui::Checkbox(TR("Show a nearest outpost button in explorable areas"), &settings_.show_nearest_button);
        c |= ui::CheckboxHelp(TR("Double click a quest to travel"), &settings_.quest_double_click,
                              TR("Double click a quest in the quest log or in easyQuest to travel to the outpost nearest to where it takes place. Only in an outpost, like GWToolbox."));
        ImGui::SeparatorText(TR("/tp aliases"));
        std::string remove;
        for (auto& [alias, dest] : settings_.aliases) {
            ImGui::PushID(alias.c_str());
            ImGui::Text("%-8s", alias.c_str());
            ImGui::SameLine();
            ImGui::TextUnformatted(game_text::MapName(dest.map_id).c_str());
            ImGui::SameLine();
            if (ImGui::SmallButton("X")) remove = alias;
            ImGui::PopID();
        }
        if (!remove.empty()) {
            settings_.aliases.erase(remove);
            c = true;
        }
        ImGui::SetNextItemWidth(80);
        ImGui::InputTextWithHint("##alias", "alias", &new_alias_);
        ImGui::SameLine();
        if (ImGui::Button(TR("Add current outpost")) && !new_alias_.empty() && GW::Map::GetInstanceType() == GW::Constants::InstanceType::Outpost) {
            settings_.aliases[text::ToLowerAscii(new_alias_)] = {static_cast<uint32_t>(GW::Map::GetMapID()), 0};
            new_alias_.clear();
            c = true;
        }
        if (c) RequestSave();
    }

    // /tp <alias|outpost name> [district]
    void HandleCommand(int argc, const LPWSTR* argv)
    {
        if (argc < 2) {
            sdk::Toast(sdk::LogLevel::Info,
                       TR("Usage: /tp <outpost or alias> [district: ae ae1 int ee fr de it es pl ru kr cn jp], /tp outpost, /tp last, /tp zm|zb|zv|zc, /tp urgoz|deep, /tp stop"));
            return;
        }
        std::vector<std::string> words;
        for (int i = 1; i < argc; ++i) words.push_back(text::ToLowerAscii(text::Narrow(argv[i])));
        if (words.size() == 1) {
            const auto& w = words.front();
            if (w == "stop") {
                StopRetry();
                scroll_.reset();
                return;
            }
            if (w == "outpost" || w == "nearest") return TravelNearestToPlayer();
            if (w == "last" || w == "back" || w == "letzter") return TravelToLastOutpost();
            if (w == "zm") return TravelZaishen(travel_api::Zaishen::Mission);
            if (w == "zb") return TravelZaishen(travel_api::Zaishen::Bounty);
            if (w == "zv") return TravelZaishen(travel_api::Zaishen::Vanquish);
            if (w == "zc") return TravelZaishen(travel_api::Zaishen::Combat);
            if (w == "urgoz") return TravelTo({static_cast<uint32_t>(MapID::Urgozs_Warren), settings_.district});
            if (w == "deep") return TravelTo({static_cast<uint32_t>(MapID::The_Deep), settings_.district});
        }
        int district = settings_.district;
        if (words.size() > 1) {
            const auto it = std::ranges::find_if(kDistricts, [&](const DistrictDef& d) { return *d.shorthand && words.back() == d.shorthand; });
            if (it != kDistricts.end()) {
                district = static_cast<int>(it - kDistricts.begin());
                words.pop_back();
            }
        }
        std::string query;
        for (const auto& w : words) query += (query.empty() ? "" : " ") + w;
        if (const auto alias = settings_.aliases.find(query); alias != settings_.aliases.end()) {
            TravelTo({alias->second.map_id, alias->second.district > 0 ? alias->second.district : district});
            return;
        }
        BuildList();
        const auto found = Matches(query, 1);
        if (found.empty()) {
            sdk::Toast(sdk::LogLevel::Warn, TR("No outpost matches \"") + query + "\"");
            return;
        }
        TravelTo({static_cast<uint32_t>(found.front()), district});
    }

    void TravelToMap(uint32_t map_id) { TravelTo({map_id, 0}); }

    // GWToolbox QuestModule: double click on a quest (quest log or easyQuest) travels to the
    // outpost nearest to where it takes place. Only from an outpost, so a double click never
    // pulls you out of an explorable area.
    bool TravelToQuest(uint32_t quest_id, uint32_t fallback_map)
    {
        if (!settings_.quest_double_click || GW::Map::GetInstanceType() != GW::Constants::InstanceType::Outpost) return false;
        MapID target = QuestTarget(quest_id);
        if (target == MapID::None && fallback_map && fallback_map < static_cast<uint32_t>(MapID::Count)) target = static_cast<MapID>(fallback_map);
        if (target == MapID::None) return false;
        TravelNearest(target);
        return true;
    }

    // GWToolbox DailyQuests "travel": quest giver first, then where the quest takes place.
    void TravelZaishen(travel_api::Zaishen kind)
    {
        const auto& quest = TodaysZaishen(kind);
        if (quest.map != MapID::None) {
            if (const auto* log = GW::QuestMgr::GetQuestLog()) {
                for (const auto& q : *log) {
                    if (q.map_to != quest.map) continue;
                    // Quest rewards are easier to collect from the Great Temple of Balthazar than from Embark Beach.
                    const auto target = q.map_to == MapID::Embark_Beach ? MapID::Great_Temple_of_Balthazar_outpost : q.map_to;
                    TravelNearest(target);
                    return;
                }
            }
        }
        auto giver = MapID::Embark_Beach;
        if (kind != travel_api::Zaishen::Vanquish && GW::Map::GetIsMapUnlocked(MapID::Great_Temple_of_Balthazar_outpost)) {
            giver = MapID::Great_Temple_of_Balthazar_outpost;
        }
        TravelTo({static_cast<uint32_t>(giver), settings_.district});
    }

    void TravelNearestToPlayer()
    {
        const auto here = GW::Map::GetMapID();
        if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Outpost) {
            sdk::Toast(sdk::LogLevel::Info, TR("You are already in an outpost"));
            return;
        }
        auto outpost = NearestOutpostToPlayer();
        if (outpost == MapID::None) outpost = NearestOutpost(here);
        if (outpost == MapID::None) {
            sdk::Toast(sdk::LogLevel::Warn, TR("No unlocked outpost found near ") + game_text::MapName(static_cast<uint32_t>(here)));
            return;
        }
        TravelTo({static_cast<uint32_t>(outpost), settings_.district});
    }

    void TravelNearest(MapID map)
    {
        const auto outpost = NearestOutpost(map);
        if (outpost == MapID::None) {
            sdk::Toast(sdk::LogLevel::Warn, TR("No unlocked outpost found near ") + game_text::MapName(static_cast<uint32_t>(map)));
            return;
        }
        TravelTo({static_cast<uint32_t>(outpost), settings_.district});
    }

protected:
    void OnSettingsLoaded() override
    {
        settings_.district = std::clamp(settings_.district, 0, static_cast<int>(kDistricts.size()) - 1);
    }

private:
    static void __cdecl OnChatCommand(GW::HookStatus*, const wchar_t*, int argc, const LPWSTR* argv)
    {
        if (g_travel) g_travel->HandleCommand(argc, argv);
    }

    void OnUIMessage(GW::HookStatus* status, GW::UI::UIMessage id, void* wparam)
    {
        if (id == GW::UI::UIMessage::kMapChange) {
            StopRetry();
            return;
        }
        // 0xb25 = "That district is full. Please select another."
        const auto* msg = static_cast<GW::UI::UIPacket::kErrorMessage*>(wparam);
        if (!(retrying_ && settings_.retry_when_full && msg && msg->message && *msg->message == 0xb25)) return;
        status->blocked = true;
        retry_at_ = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    }

    void InstallQuestLogHook()
    {
        if (g_quest_row_func) return;
        const uintptr_t assertion = GW::Scanner::FindAssertion("CtlFrameList.cpp", "selection", 0, 0);
        const uintptr_t func = assertion ? GW::Scanner::ToFunctionStart(assertion, 0xfff) : 0;
        if (!func) {
            sdk::Log(sdk::LogLevel::Warn, id_, "quest log list callback not found: double click on a quest will not travel");
            return;
        }
        g_quest_row_func = reinterpret_cast<GW::UI::UIInteractionCallback>(func);
        if (GW::Hook::CreateHook(&g_quest_row_func, &OnQuestLogRow, &g_quest_row_ret) != 0) {
            sdk::Log(sdk::LogLevel::Warn, id_, "could not hook the quest log list callback");
            g_quest_row_func = nullptr;
            return;
        }
        GW::Hook::EnableHooks(g_quest_row_func);
    }

    static void RemoveQuestLogHook()
    {
        if (!g_quest_row_func) return;
        GW::Hook::DisableHooks(g_quest_row_func);
        GW::Hook::RemoveHook(g_quest_row_func);
        g_quest_row_func = nullptr;
        g_quest_travel = 0;
    }

    void BuildList()
    {
        if (!outposts_.empty()) return;
        for (uint32_t i = 1; i < static_cast<uint32_t>(MapID::Count); ++i) {
            const auto id = static_cast<MapID>(i);
            if (IsOutpost(id)) outposts_.push_back(id);
        }
    }

    std::vector<MapID> Matches(const std::string& query, size_t limit) const
    {
        std::vector<MapID> starts, contains;
        std::vector<std::string> seen;
        const bool pre = IsPreSearing(GW::Map::GetMapID());
        for (const auto id : outposts_) {
            if (IsPreSearing(id) != pre) continue;
            const auto& name = game_text::MapName(static_cast<uint32_t>(id));
            if (name.empty() || name == " " || std::ranges::find(seen, name) != seen.end()) continue;
            const auto lower = text::ToLowerAscii(name);
            if (lower.starts_with(query)) starts.push_back(id);
            else if (lower.find(query) != std::string::npos) contains.push_back(id);
            else continue;
            seen.push_back(name);
        }
        auto by_name = [](MapID a, MapID b) { return game_text::MapName(static_cast<uint32_t>(a)) < game_text::MapName(static_cast<uint32_t>(b)); };
        std::ranges::sort(starts, by_name);
        std::ranges::sort(contains, by_name);
        starts.insert(starts.end(), contains.begin(), contains.end());
        if (starts.size() > limit) starts.resize(limit);
        return starts;
    }

    void TravelTo(const Destination& dest)
    {
        const auto id = static_cast<MapID>(dest.map_id);
        if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading || !dest.map_id) return;
        if (NeedsScroll(id)) {
            StartScroll(id, dest.district);
            if (settings_.close_on_travel) close_requested_ = true;
            return;
        }
        if (!IsOutpost(id)) {
            // Explorable areas and dungeons: the nearest outpost you have (GWToolbox does the same).
            const auto outpost = NearestOutpost(id);
            if (outpost == MapID::None) {
                sdk::Toast(sdk::LogLevel::Warn, TR("No unlocked outpost found near ") + game_text::MapName(dest.map_id));
                return;
            }
            return TravelTo({static_cast<uint32_t>(outpost), dest.district});
        }
        if (!GW::Map::GetIsMapUnlocked(id)) {
            sdk::Toast(sdk::LogLevel::Warn, TR("This character has not unlocked ") + game_text::MapName(dest.map_id));
            return;
        }
        const auto& d = kDistricts[static_cast<size_t>(std::clamp(dest.district, 0, static_cast<int>(kDistricts.size()) - 1))];
        if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Outpost && GW::Map::GetMapID() == id && d.district == District::Current) {
            sdk::Toast(sdk::LogLevel::Info, TR("You are already there"));
            return;
        }
        pending_ = dest;
        retrying_ = true;
        SendTravel(dest);
        if (settings_.close_on_travel) close_requested_ = true;
    }

    static void SendTravel(const Destination& dest)
    {
        const auto& d = kDistricts[static_cast<size_t>(std::clamp(dest.district, 0, static_cast<int>(kDistricts.size()) - 1))];
        const auto id = static_cast<MapID>(dest.map_id);
        const auto district = d.district;
        const int number = d.number;
        GW::GameThread::Enqueue([id, district, number] { GW::Map::Travel(id, district, number); });
    }

    void StopRetry()
    {
        retrying_ = false;
        retry_at_.reset();
    }

    // --- Passage scrolls (GWToolbox ScrollToOutpost): go to Embark Beach (or the outpost the scroll
    // belongs to) and use the scroll there, taken from your bags or Xunlai storage.
    struct ScrollTrip {
        MapID target;
        MapID from;
        int district;
        bool travelling = false;
        std::chrono::steady_clock::time_point started;
    };

    static uint32_t ScrollModel(MapID target) { return target == MapID::The_Deep ? kDeepScroll : kUrgozScroll; }

    static GW::Item* FindScroll(MapID target)
    {
        return GW::Items::GetItemByModelId(ScrollModel(target), static_cast<int>(GW::Constants::Bag::Backpack),
                                           static_cast<int>(GW::Constants::Bag::Storage_14));
    }

    void StartScroll(MapID target, int district)
    {
        if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Outpost && !FindScroll(target)) {
            sdk::Toast(sdk::LogLevel::Warn, TR("No passage scroll to ") + game_text::MapName(static_cast<uint32_t>(target)) + TR(" in your bags or storage"));
            return;
        }
        scroll_ = ScrollTrip{target, GW::Map::GetMapID(), district, false, std::chrono::steady_clock::now()};
    }

    void UpdateScroll()
    {
        if (!scroll_) return;
        if (std::chrono::steady_clock::now() - scroll_->started > std::chrono::minutes(2)) {
            scroll_.reset();
            return;
        }
        if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading || !GW::Map::GetIsMapLoaded()) return;
        const auto map = GW::Map::GetMapID();
        if (map == scroll_->target) {
            scroll_.reset();
            return;
        }
        const bool in_outpost = GW::Map::GetInstanceType() == GW::Constants::InstanceType::Outpost;
        if (in_outpost && !GW::PartyMgr::GetIsPartyLoaded()) return;
        const bool ready = in_outpost && (map == MapID::Embark_Beach || (scroll_->target == MapID::The_Deep && map == MapID::Cavalon_outpost) ||
                                          (scroll_->target == MapID::Urgozs_Warren && map == MapID::House_zu_Heltzer_outpost));
        if (!ready && map != scroll_->from) {
            scroll_.reset();  // you went somewhere else meanwhile
            return;
        }
        if (!ready) {
            if (!scroll_->travelling) {
                scroll_->travelling = true;
                SendTravel({static_cast<uint32_t>(MapID::Embark_Beach), scroll_->district});
            }
            return;
        }
        const GW::Item* scroll = FindScroll(scroll_->target);
        if (!scroll) {
            sdk::Toast(sdk::LogLevel::Warn, TR("No passage scroll to ") + game_text::MapName(static_cast<uint32_t>(scroll_->target)) + TR(" in your bags or storage"));
        }
        else {
            const uint32_t item_id = scroll->item_id;
            GW::GameThread::Enqueue([item_id] {
                if (const auto* item = GW::Items::GetItemById(item_id)) GW::Items::UseItem(item);
            });
        }
        scroll_.reset();
    }

    GW::HookEntry chat_entry_;
    GW::HookEntry ui_entry_;
    std::vector<MapID> outposts_;
    std::string search_;
    std::string new_alias_;
    Destination pending_{};
    bool retrying_ = false;
    bool close_requested_ = false;
    std::optional<std::chrono::steady_clock::time_point> retry_at_;
    int confirm_remove_ = -1;
    std::optional<ScrollTrip> scroll_;
};

}

namespace travel_api {

bool Available()
{
    return g_travel != nullptr;
}

void TravelZaishen(Zaishen kind)
{
    if (g_travel) g_travel->TravelZaishen(kind);
}

bool OutpostFor(uint32_t map_id, uint32_t* outpost, float* world_x, float* world_y)
{
    const auto id = NearestOutpost(static_cast<MapID>(map_id));
    float x = 0, y = 0;
    if (id == MapID::None || !MapLabelPos(GW::Map::GetMapInfo(id), &x, &y)) return false;
    *outpost = static_cast<uint32_t>(id);
    *world_x = x;
    *world_y = y;
    return true;
}

void TravelToMap(uint32_t map_id)
{
    if (g_travel) return g_travel->TravelToMap(map_id);
    const auto id = NearestOutpost(static_cast<MapID>(map_id));
    if (id == MapID::None || NeedsScroll(id)) {
        sdk::Toast(sdk::LogLevel::Warn, TR("No unlocked outpost found near ") + game_text::MapName(map_id));
        return;
    }
    GW::GameThread::Enqueue([id] { GW::Map::Travel(id, District::Current, 0); });
}

bool TravelToQuest(uint32_t quest_id, uint32_t fallback_map)
{
    if (g_travel) return g_travel->TravelToQuest(quest_id, fallback_map);
    if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Outpost) return false;
    MapID target = QuestTarget(quest_id);
        if (target == MapID::None && fallback_map && fallback_map < static_cast<uint32_t>(MapID::Count)) target = static_cast<MapID>(fallback_map);
    if (target == MapID::None) return false;
    TravelToMap(static_cast<uint32_t>(target));
    return true;
}

}

sdk::IModule* CreateTravel()
{
    return new Travel();
}

}
