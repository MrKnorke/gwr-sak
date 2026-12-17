#include "BuiltinModules.h"
#include "DailyQuests.h"
#include "EasyQuestHistory.h"
#include "EasyQuestLogic.h"
#include "QuestWikiData.h"
#include "TravelApi.h"
#include "WorldMarkersApi.h"

#include "GameText.h"
#include "MapGeometry.h"
#include "QuestRoute.h"
#include "WikiCache.h"
#include "WikiImages.h"

#include <gwr/sdk/ModuleBase.h>
#include <gwr/sdk/Widget.h>
#include <gwr/ui/Widgets.h>
#include <gwr/ui/Theme.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/GameEntities/Map.h>
#include <GWCA/GameEntities/Quest.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/CameraMgr.h>
#include <GWCA/Managers/EffectMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/MerchantMgr.h>
#include <GWCA/Managers/QuestMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>
#include <GWCA/Managers/UIMgr.h>

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <deque>
#include <format>
#include <future>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <gwr/I18n.h>

// easyQuest: the quests in your log as one route, like a navigation system. Each quest's current
// marker is a stop; the order is the cheapest open path through them (walking on this map, walking
// across borders or travelling to an outpost), planned again whenever a quest updates or you change
// maps. NPCs with a quest to offer join the route: in a town all of them come first, elsewhere
// those that cost little detour. Buff givers come first: a Sunspear Scout, Whispers Informant or
// Kurzick/Luxon Priest nearby while you lack its bounty or blessing, and in Eye of the North every
// blessing giver on the map (each shrine pays out again), the nearest first. The next quest stop becomes the game's active quest, so the
// Minimap and the Mission Map draw the walkable path to it; a small widget points the way.
//
// In a mission it points the way to whichever open goal is nearest, objectives and bonus alike: the
// game has no positions for mission objectives, so easyQuest records where each objective was done
// (keeping the best run per mission, bonus first) and adds what it can see now: the mission marker,
// NPCs with a task, and when nothing else is known the nearest foe. The way is the recorded trail
// when the goal lies ahead on it, else the walkable path on the map.
//
// With markers of your own on the world map (Shift+click there), the route is those markers
// instead: always the nearest one next, with only reputation bounties and blessings on the way
// (no quests, no quest givers). A marker counts as reached once you are near it; then the next.
namespace gwr::core {

inline namespace easy_quest_impl {

namespace eq = easy_quest;
namespace mg = map_geometry;
using SteadyClock = std::chrono::steady_clock;

constexpr float kGwinchesPerUnit = 96.0f;
constexpr float kRunSpeed = 288.0f;                         // gwinches per second
constexpr auto kSettle = std::chrono::milliseconds(600);    // quest packets come in bursts
constexpr auto kRequestGap = std::chrono::milliseconds(150);
constexpr size_t kMaxPathStops = 12;                        // same-map stops measured on the walkable graph
constexpr float kArrived = 250.0f;                          // gwinches
constexpr float kTrailSpacing = 250.0f;                     // gwinches between recorded trail points
constexpr float kTrailLookahead = 600.0f;
constexpr float kTrailLeave = 1500.0f;                      // farther from the recorded run: walk the map's paths
constexpr float kEnemyRange = 5000.0f;                      // compass range
constexpr auto kGoalPathGap = std::chrono::milliseconds(400);
constexpr size_t kMinTrail = 10;                            // shorter runs are not worth keeping
constexpr uint32_t kObjectiveBullet = 0x1;                  // GWToolbox ActiveQuestWidget
constexpr uint32_t kObjectiveCompleted = 0x2;
constexpr float kBuffRange = 5000.0f;                       // a buff giver this near comes first (compass range)
constexpr float kTurnInNear = 20.0f;                        // seconds: a finished quest this near is handed in first
constexpr float kSameGiver = 300.0f;                        // a remembered giver within this of an NPC is that NPC
constexpr uint32_t kBlessingButton = 0x1b;                  // dialog button icon of a bounty/blessing offer (GWToolbox)
constexpr uint32_t kNoSkill = 0xFFFFFFFF;
constexpr float kMarkerReached = 1000.0f;                   // gwinches: world map markers are not exact
constexpr float kCollectorAtMarker = 600.0f;                // gwinches: a collector this near a quest marker is that step
constexpr float kSameMarker = 100.0f;                       // gwinches: a held quest's marker has not moved

// Kinds of buff givers. With one of a kind's effects you need no giver of that kind, except in
// Eye of the North: there every giver counts (each shrine gives reputation again).
enum class BuffKind : uint8_t { Sunspear, Lightbringer, Kurzick, Luxon, EyeOfTheNorth, Other };

using S = GW::Constants::SkillID;
// Monster Hunt is both a Sunspear (Vabbi) and a Lightbringer (Realm of Torment) bounty: it counts for both.
constexpr S kSunspearBounties[] = {
    S::Corsair_Bounty, S::Corsair_Bounty1, S::Corsair_Bounty2, S::Corsair_Bounty3,
    S::Kournan_Bounty, S::Kournan_Bounty1, S::Kournan_Bounty2, S::Kournan_Bounty3,
    S::Skale_Hunt, S::Skale_Hunt1, S::Skale_Hunt2, S::Skale_Hunt3, S::Skale_Hunt4,
    S::Mandragor_Hunt, S::Mandragor_Hunt1, S::Mandragor_Hunt2, S::Mandragor_Hunt3, S::Mandragor_Hunt4, S::Mandragor_Hunt5,
    S::Insect_Hunt, S::Insect_Hunt1, S::Insect_Hunt2, S::Insect_Hunt3, S::Insect_Hunt4,
    S::Plant_Hunt, S::Plant_Hunt1, S::Plant_Hunt2, S::Plant_Hunt3, S::Plant_Hunt4,
    S::Undead_Hunt, S::Undead_Hunt1, S::Undead_Hunt2, S::Undead_Hunt3,
    S::Skree_Battle, S::Skree_Battle1, S::Skree_Battle2, S::Skree_Battle3,
    S::Heket_Hunt, S::Heket_Hunt1, S::Heket_Hunt2, S::Heket_Hunt3,
    S::Minotaur_Hunt, S::Minotaur_Hunt1, S::Minotaur_Hunt2,
    S::Giant_Hunt, S::Giant_Hunt1, S::Giant_Hunt2,
    S::Monster_Hunt, S::Monster_Hunt1, S::Monster_Hunt2, S::Monster_Hunt3, S::Monster_Hunt4,
    S::Monster_Hunt5, S::Monster_Hunt6, S::Monster_Hunt7, S::Monster_Hunt8,
};
constexpr S kLightbringerBounties[] = {
    S::Anguish_Hunt, S::Anguish_Hunt1, S::Demon_Hunt,
    S::Dhuum_Battle, S::Dhuum_Battle1, S::Dhuum_Battle2,
    S::Margonite_Battle, S::Margonite_Battle1, S::Margonite_Battle2,
    S::Menzies_Battle, S::Menzies_Battle1, S::Menzies_Battle2,
    S::Elemental_Hunt, S::Elemental_Hunt1, S::Elemental_Hunt2, S::Elemental_Hunt3, S::Elemental_Hunt4,
    S::Monolith_Hunt, S::Monolith_Hunt1, S::Monolith_Hunt2, S::Monolith_Hunt3,
    S::Titan_Hunt, S::Titan_Hunt1, S::Titan_Hunt2,
    S::Monster_Hunt, S::Monster_Hunt1, S::Monster_Hunt2, S::Monster_Hunt3, S::Monster_Hunt4,
    S::Monster_Hunt5, S::Monster_Hunt6, S::Monster_Hunt7, S::Monster_Hunt8,
};
constexpr S kKurzickBlessings[] = {S::Blessing_of_the_Kurzicks, S::Blessing_of_the_Kurzicks1};
constexpr S kLuxonBlessings[] = {S::Blessing_of_the_Luxons};
constexpr S kEotnBlessings[] = {
    S::Vanguard_Patrol, S::Vanguard_Patrol_Rank2, S::Vanguard_Patrol_Rank3, S::Vanguard_Patrol_Rank4, S::Veteran_Vanguard_Patrol,
    S::Dwarven_Raider, S::Dwarven_Raider_Rank2, S::Dwarven_Raider_Rank3, S::Dwarven_Raider_Rank4, S::Veteran_Dwarven_Raider,
    S::Norn_Hunting_Party, S::Norn_Hunting_Party_Rank2, S::Norn_Hunting_Party_Rank3, S::Norn_Hunting_Party_Rank4, S::Veteran_Norn_Hunting_Party,
    S::Asuran_Bodyguard, S::Asuran_Bodyguard_Rank2, S::Asuran_Bodyguard_Rank3, S::Asuran_Bodyguard_Rank4, S::Veteran_Asuran_Bodyguard,
};

std::span<const S> EffectsOf(BuffKind k)
{
    switch (k) {
    case BuffKind::Sunspear: return kSunspearBounties;
    case BuffKind::Lightbringer: return kLightbringerBounties;
    case BuffKind::Kurzick: return kKurzickBlessings;
    case BuffKind::Luxon: return kLuxonBlessings;
    case BuffKind::EyeOfTheNorth: return kEotnBlessings;
    case BuffKind::Other: break;
    }
    return {};
}

// The kind a bounty or blessing belongs to (Other for one of no kind above).
BuffKind KindOfSkill(uint32_t skill)
{
    for (const auto k : {BuffKind::EyeOfTheNorth, BuffKind::Kurzick, BuffKind::Luxon, BuffKind::Sunspear, BuffKind::Lightbringer}) {
        if (std::ranges::contains(EffectsOf(k), static_cast<S>(skill))) return k;
    }
    return BuffKind::Other;
}

// Buff givers by English name (so any game language works). Asura krewe members end in
// " Krewe Member"; the Norn have names of their own: easyQuest learns them (and anyone else)
// when they offer you a blessing.
struct GiverName {
    std::string_view name;
    bool suffix = false;
    BuffKind kind;
};
constexpr GiverName kGiverNames[] = {
    {"Sunspear Scout", false, BuffKind::Sunspear},     {"Vabbian Scout", false, BuffKind::Sunspear},
    {"Wandering Priest", false, BuffKind::Sunspear},   {"Ghostly Scout", false, BuffKind::Sunspear},
    {"Whispers Informant", false, BuffKind::Lightbringer}, {"Ghostly Priest", false, BuffKind::Lightbringer},
    {"Forgotten Warden", false, BuffKind::Lightbringer},
    {"Kurzick Priest", false, BuffKind::Kurzick},      {"Luxon Priest", false, BuffKind::Luxon},
    {"Ascalonian Refugee", false, BuffKind::EyeOfTheNorth}, {"Ebon Vanguard Scout", false, BuffKind::EyeOfTheNorth},
    {"Beacon of Droknar", false, BuffKind::EyeOfTheNorth},  {" Krewe Member", true, BuffKind::EyeOfTheNorth},
};

std::optional<BuffKind> KindOfName(std::string_view name)
{
    if (name.empty()) return std::nullopt;
    for (const auto& g : kGiverNames) {
        if (g.suffix ? name.ends_with(g.name) : name == g.name) return g.kind;
    }
    return std::nullopt;
}

struct MapOrigin {
    uint32_t map_id = 0;
    float x = 0, y = 0;  // world map position of game point (0, 0)
};

struct GuidePoint {
    uint32_t objective_id = 0;
    uint32_t trail_index = 0;  // where on the trail it was done
    float x = 0, y = 0;
    bool bonus = false;
};

// The best recorded run of a mission.
struct MissionGuide {
    uint32_t map_id = 0;
    bool bonus_done = false;
    std::vector<eq::Vec2> trail;  // gwinches
    std::vector<GuidePoint> points;
};

// Someone who offered you a bounty or blessing in a dialog.
struct KnownGiver {
    uint32_t map_id = 0;
    float x = 0, y = 0;
    uint32_t skill_id = 0;  // the bounty or blessing offered
};

struct EasyQuestSettings {
    bool auto_activate = true;
    bool show_navi = true;
    float navi_size = 18.0f;
    float travel_seconds = 30.0f;
    bool include_givers = true;
    float giver_detour = 30.0f;  // seconds a quest giver may add outside towns
    bool buff_givers = true;     // bounty and blessing givers first (see BuffKind)
    std::vector<KnownGiver> givers;  // NPCs that offered you a blessing, by map and place
    bool mission_guide = true;
    DailySettings daily;  // the Dailies tab
    int history_filter = -1;  // history tab: -1 = all, else a history Kind
    bool guide_markers = true;   // your world map markers instead of quests, while any is open
    std::vector<MapOrigin> origins;  // areas visited with easyQuest, to place markers on other maps
    std::vector<MissionGuide> missions;
};

enum class StopKind { Quest, Giver, Buff, Marker };

struct Stop {
    StopKind kind = StopKind::Quest;
    uint32_t quest_id = 0;  // Quest
    uint32_t agent_id = 0;  // Giver, Buff (a Buff remembered out of sight: kFarGiver | its index)
    BuffKind buff = BuffKind::Other;
    bool buff_first = false;  // the giver to go to first for this kind of buff; else a stop on the way
    std::wstring name;      // encoded quest name
    uint32_t map = 0;
    pathing::Vec2 marker;
    bool completed = false;
    eq::Place place;
    uint32_t outpost = 0;
    // Marker
    uint32_t marker_id = 0;
    uint32_t skill_id = 0;
    std::string items;
    std::string boss;
};

struct StopKey {
    StopKind kind = StopKind::Quest;
    uint32_t id = 0;
    bool operator==(const StopKey&) const = default;
};

struct Outpost {
    bool ok = false;
    uint32_t id = 0;
    float x = 0, y = 0;
};

struct PathResult {
    uint64_t plan = 0;
    std::vector<std::vector<float>> gwinches;
};

struct ObjectiveView {
    uint32_t id = 0;
    bool bullet = false;
    bool completed = false;
    bool bonus = false;
    std::wstring text;  // encoded
};

// The mission run being recorded.
struct Run {
    uint32_t map = 0;
    std::vector<eq::Vec2> trail;
    std::vector<GuidePoint> points;
    std::unordered_map<uint32_t, bool> completed;  // objective id -> done at the last look
    bool any_bonus = false;
    bool bonus_done = false;
};

bool ValidMarker(const GW::GamePos& p)
{
    return std::isfinite(p.x) && std::isfinite(p.y) && !(p.x == 0 && p.y == 0) && std::abs(p.x) < 1e6f && std::abs(p.y) < 1e6f;
}

std::string FormatTime(float seconds)
{
    if (!std::isfinite(seconds) || seconds >= eq::kUnreachable) return "?";
    const int s = static_cast<int>(std::lround(std::max(seconds, 0.0f)));
    if (s >= 3600) return std::format("{}:{:02}:{:02}", s / 3600, s / 60 % 60, s % 60);
    return std::format("{}:{:02}", s / 60, s % 60);
}

uint32_t CurrentMap()
{
    return static_cast<uint32_t>(GW::Map::GetMapID());
}

bool IsQuestGiver(const GW::AgentLiving* l, uint32_t me)
{
    return l && l->agent_id != me && l->IsNPC() && l->GetHasQuest() && !l->GetIsDead() && std::isfinite(l->pos.x) && std::isfinite(l->pos.y);
}

constexpr uint32_t kFarGiver = 0x80000000u;  // agent ids of remembered givers you cannot see

// Whether you have one of this kind's bounties or blessings (`skill` for BuffKind::Other).
// A Sunspear or Lightbringer bounty: an effect of skill type Bounty that is none of the blessings
// above. The lists miss variants (each rank and hard mode is a skill of its own), the type does not.
bool IsReputationBounty(S skill)
{
    if (KindOfSkill(static_cast<uint32_t>(skill)) != BuffKind::Other) return false;
    const auto* data = GW::SkillbarMgr::GetSkillConstantData(skill);
    return data && data->type == GW::Constants::SkillType::Bounty;
}

bool HasBuff(BuffKind kind, uint32_t skill = kNoSkill)
{
    const auto* effects = GW::Effects::GetPlayerEffects();
    if (!effects) return false;
    const auto list = EffectsOf(kind);
    const bool bounty = kind == BuffKind::Sunspear || kind == BuffKind::Lightbringer;
    for (const auto& e : *effects) {
        if (kind == BuffKind::Other ? static_cast<uint32_t>(e.skill_id) == skill : std::ranges::contains(list, e.skill_id)) return true;
        if (bounty && IsReputationBounty(e.skill_id)) return true;
    }
    return false;
}

bool IsLiveNpc(const GW::AgentLiving* l, uint32_t me)
{
    return l && l->agent_id != me && l->IsNPC() && !l->GetIsDead() && std::isfinite(l->pos.x) && std::isfinite(l->pos.y);
}

class EasyQuest final : public sdk::ModuleBase<EasyQuestSettings> {
public:
    EasyQuest() : ModuleBase("easy_quest") {}

    void __cdecl Terminate() override
    {
        GW::UI::RemoveUIMessageCallback(&dialog_entry_);
        history_.Terminate();
        dailies_.Terminate();
        world_markers::SetNext(0);
        if (job_.valid()) job_.wait();
        if (goal_job_.valid()) goal_job_.wait();
        wiki_.Join();
    }

    void __cdecl Update(float dt) override { history_.Update(dt); }

    void __cdecl Draw(bool* visible) override
    {
        Tick();
        if (settings_.show_navi) DrawNavi();
        // The quest map window is independent: it stays open when the main window is closed.
        if (*visible) {
            ImGui::SetNextWindowSize(ImVec2(960, 560), ImGuiCond_FirstUseEver);
            if (ImGui::Begin(TR("easyQuest##gwr"), visible)) DrawWindow();
            ImGui::End();
            // A double click that travels to a quest closes the window: you are on your way.
            if (std::exchange(close_window_, false)) *visible = false;
        }
        DrawMapWindow();
    }

    void __cdecl DrawSettings() override
    {
        bool changed = ImGui::Checkbox(TR("Make the next stop the active quest"), &settings_.auto_activate);
        ImGui::TextDisabled(TR("The Minimap and the Mission Map then draw the walkable path to it."));
        changed |= ImGui::Checkbox(TR("Show the navigation widget"), &settings_.show_navi);
        changed |= ImGui::SliderFloat(TR("Widget size"), &settings_.navi_size, 12.0f, 40.0f, TR("%.0f px"));
        changed |= ImGui::SliderFloat(TR("Cost of a map travel"), &settings_.travel_seconds, 5.0f, 180.0f, "%.0f s");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("How many seconds of running one travel (loading screen included) is worth.\nHigher: walk more, travel less."));

        ImGui::SeparatorText(TR("Quest givers"));
        changed |= ImGui::Checkbox(TR("Plan quest givers (NPCs with a quest to offer)"), &settings_.include_givers);
        ImGui::BeginDisabled(!settings_.include_givers);
        changed |= ImGui::SliderFloat(TR("Detour for a quest giver"), &settings_.giver_detour, 0.0f, 180.0f, "%.0f s");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Outside towns a quest giver joins the route when it adds at most this much.\nIn a town every quest giver comes first."));
        ImGui::EndDisabled();

        ImGui::SeparatorText(TR("Bounties and blessings"));
        changed |= ImGui::Checkbox(TR("Plan bounty and blessing givers first"), &settings_.buff_givers);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip(TR("Sunspear and Lightbringer bounties, Kurzick and Luxon blessings: the nearest giver first\n"
                              "while you lack that buff. Eye of the North: every blessing giver on the map (shrine\n"
                              "rewards), the nearest first. Anyone who offers you a blessing is remembered."));
        }
        ImGui::TextDisabled(TR("%zu blessing givers remembered."), settings_.givers.size());
        ImGui::SameLine();
        if (ImGui::SmallButton(TR("Forget##givers"))) {
            settings_.givers.clear();
            changed = true;
        }

        ImGui::SeparatorText(TR("World map markers"));
        changed |= ImGui::Checkbox(TR("Guide to my world map markers"), &settings_.guide_markers);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip(TR("Shift+click the world map (a spot, an elite skill or a green item) to set markers.\n"
                              "While any is open the route is those markers, always the nearest next, with only\n"
                              "reputation bounties and blessings on the way: no quests, no quest givers."));
        }

        ImGui::SeparatorText(TR("Missions"));
        changed |= ImGui::Checkbox(TR("Guide through missions (bonus included)"), &settings_.mission_guide);
        ImGui::TextDisabled(TR("%zu missions recorded, %zu of them with the bonus."), settings_.missions.size(),
                            static_cast<size_t>(std::ranges::count(settings_.missions, true, &MissionGuide::bonus_done)));
        ImGui::SameLine();
        if (ImGui::SmallButton(TR("Forget all"))) ImGui::OpenPopup(TR("forget missions?"));
        if (ImGui::BeginPopup("forget missions?")) {
            ImGui::TextUnformatted(TR("Forget every recorded mission route?"));
            if (ImGui::Button(TR("Forget"))) {
                settings_.missions.clear();
                changed = true;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button(TR("Cancel"))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }

        ImGui::SeparatorText(TR("Dailies"));
        changed |= dailies_.DrawOptions(settings_.daily);

        ImGui::SeparatorText(TR("History"));
        history_.DrawSettings();

        ImGui::SeparatorText(TR("Areas"));
        ImGui::TextDisabled(TR("%zu areas remembered for placing quest markers on other maps."), settings_.origins.size());
        ImGui::SameLine();
        if (ImGui::SmallButton(TR("Forget"))) {
            settings_.origins.clear();
            changed = true;
        }
        if (changed) {
            RequestSave();
            Replan();
        }
    }

protected:
    void OnSettingsLoaded() override
    {
        settings_.navi_size = std::clamp(settings_.navi_size, 12.0f, 40.0f);
        settings_.travel_seconds = std::clamp(settings_.travel_seconds, 5.0f, 180.0f);
        settings_.giver_detour = std::clamp(settings_.giver_detour, 0.0f, 180.0f);
        Replan();
    }

private:
    // --- When to plan ---------------------------------------------------------------------------

    void Replan()
    {
        dirty_ = true;
        dirty_at_ = SteadyClock::time_point{};
    }

    void Tick()
    {
        const auto now = SteadyClock::now();
        if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading || !GW::Map::GetIsMapLoaded()) {
            if (!loading_seen_) FinishRun();
            loading_seen_ = true;
            return;
        }
        const uint32_t map = CurrentMap();
        if (loading_seen_ || map != map_) {
            if (map != map_) FinishRun();
            loading_seen_ = false;
            map_ = map;
            outposts_.clear();
            talked_.clear();
            goal_key_.reset();
            goal_path_.clear();
            show_mission_ = true;
            RememberOrigin();
            QueueMarkerRequests();
            dirty_ = true;
            dirty_at_ = now;
        }
        ReadObjectives();
        in_mission_ = settings_.mission_guide && GW::Map::GetInstanceType() == GW::Constants::InstanceType::Explorable &&
                      std::ranges::any_of(objectives_, &ObjectiveView::bullet);
        if (in_mission_) {
            Record();
            return;  // the quest route waits until you are out of the mission
        }
        open_markers_ = settings_.guide_markers && world_markers::Available() ? world_markers::Open() : std::vector<world_markers::Marker>{};
        marker_mode_ = !open_markers_.empty();
        if (const uint64_t sig = Signature(); sig != signature_) {
            signature_ = sig;
            dirty_ = true;
            dirty_at_ = now;
        }
        PumpMarkerRequests(now);
        if (dirty_ && now - dirty_at_ >= kSettle) {
            dirty_ = false;
            Collect();
            Order();
        }
        MeasurePaths();
        LeaveGiverBehind();
    }

    // A quest giver keeps its "!" while it has any quest you could take (often the next one of the
    // chain you are doing), so once you have been at it, it leaves the route until you change maps.
    // So does a buff giver: once there, the bounty or blessing is yours to take (or not).
    void LeaveGiverBehind()
    {
        const Stop* next = Next();
        pathing::Vec2 me;
        if (!next || next->kind == StopKind::Quest || !PlayerPos(&me)) return;
        if (next->kind == StopKind::Marker) {
            if (dirty_ || next->map != map_ || std::hypot(next->marker.x - me.x, next->marker.y - me.y) >= kMarkerReached) return;
            world_markers::SetReached(next->marker_id);
            Replan();
            return;
        }
        const auto at = LivePos(*next);
        if (dirty_ || std::hypot(at.x - me.x, at.y - me.y) >= kArrived) return;
        talked_.push_back(next->agent_id);
        Replan();
    }

    // Changes whenever a quest is added, removed, completed or its marker moves (a new step), and
    // whenever a quest giver appears or loses its marker.
    [[nodiscard]] uint64_t Signature() const
    {
        uint64_t h = 1469598103934665603ull;
        auto mix = [&h](uint64_t v) {
            h ^= v;
            h *= 1099511628211ull;
        };
        if (const auto* log = GW::QuestMgr::GetQuestLog()) {
            for (const auto& q : *log) {
                mix(static_cast<uint32_t>(q.quest_id));
                mix(static_cast<uint32_t>(q.map_to));
                mix(q.log_state & 0x2);
                if (ValidMarker(q.marker)) {
                    mix(static_cast<uint64_t>(static_cast<int64_t>(std::lround(q.marker.x / 50.0f))));
                    mix(static_cast<uint64_t>(static_cast<int64_t>(std::lround(q.marker.y / 50.0f))));
                }
                else {
                    mix(0xFFFF);
                }
            }
        }
        mix(marker_mode_ ? 0x4D4Dull : 0);
        for (const auto& m : open_markers_) mix(0x4D000000ull | m.id);
        if (settings_.include_givers && !marker_mode_) {
            const uint32_t me = GW::Agents::GetControlledCharacterId();
            if (const auto* agents = GW::Agents::GetAgentArray()) {
                for (const GW::Agent* a : *agents) {
                    if (const auto* l = a ? a->GetAsAgentLiving() : nullptr; IsQuestGiver(l, me)) mix(0x51000000ull | l->agent_id);
                }
            }
        }
        for (const auto& g : BuffGivers()) {
            mix(0x55000000ull | g.agent_id);
            mix(g.buff_first);
        }
        return h;
    }

    // --- Bounty and blessing givers ---------------------------------------------------------------

    void __cdecl Initialize() override
    {
        history_.Initialize();
        dailies_.Initialize();
        for (const auto msg : {GW::UI::UIMessage::kDialogBody, GW::UI::UIMessage::kDialogButton}) {
            GW::UI::RegisterUIMessageCallback(&dialog_entry_, msg, [this](GW::HookStatus*, GW::UI::UIMessage m, void* wparam, void*) {
                OnDialog(m, wparam);
            }, 0x500);
        }
        GW::UI::RegisterUIMessageCallback(&dialog_entry_, GW::UI::UIMessage::kVendorWindow, [this](GW::HookStatus*, GW::UI::UIMessage, void* wparam, void*) {
            OnVendor(static_cast<const GW::UI::UIPacket::kVendorWindow*>(wparam));
        }, 0x500);
    }

    // A collector's trade window at a quest's marker: that step wants items you bring. If you had
    // them you would trade and the quest would move on; while it does not, the quest is on hold, out
    // of the route, until its marker moves (the trade is done) or you take it back in the list.
    void OnVendor(const GW::UI::UIPacket::kVendorWindow* packet)
    {
        if (!packet || packet->transaction_type != GW::Merchant::TransactionType::CollectorBuy) return;
        const auto* log = GW::QuestMgr::GetQuestLog();
        if (!log) return;
        const uint32_t map = CurrentMap();
        bool held = false;
        // The agent id is in `unk` (GWToolbox); merchant_agent_id is checked too.
        for (const uint32_t id : {packet->unk, packet->merchant_agent_id}) {
            const auto* a = id ? GW::Agents::GetAgentByID(id) : nullptr;
            const auto* l = a ? a->GetAsAgentLiving() : nullptr;
            if (!l || !std::isfinite(l->pos.x) || !std::isfinite(l->pos.y)) continue;
            for (const auto& q : *log) {
                if (static_cast<uint32_t>(q.map_to) != map || (q.log_state & 0x2) || !ValidMarker(q.marker)) continue;
                if (std::hypot(q.marker.x - l->pos.x, q.marker.y - l->pos.y) >= kCollectorAtMarker) continue;
                const auto quest = static_cast<uint32_t>(q.quest_id);
                std::erase_if(held_, [&](const Held& h) { return h.quest_id == quest; });
                held_.push_back({quest, {q.marker.x, q.marker.y}});
                held = true;
            }
            if (held) break;
        }
        if (held) Replan();
    }

    // Remembers whoever offers you a bounty or blessing, where they stand.
    void OnDialog(GW::UI::UIMessage m, void* wparam)
    {
        if (m == GW::UI::UIMessage::kDialogBody) {
            const auto* info = static_cast<GW::UI::DialogBodyInfo*>(wparam);
            dialog_agent_ = info ? info->agent_id : 0;
            return;
        }
        const auto* button = static_cast<GW::UI::DialogButtonInfo*>(wparam);
        if (!button || button->button_icon != kBlessingButton || button->skill_id == kNoSkill || !dialog_agent_) return;
        if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Explorable) return;
        const auto* a = GW::Agents::GetAgentByID(dialog_agent_);
        const auto* l = a ? a->GetAsAgentLiving() : nullptr;
        if (!l || !std::isfinite(l->pos.x) || !std::isfinite(l->pos.y)) return;
        const uint32_t map = CurrentMap();
        for (auto& g : settings_.givers) {
            if (g.map_id == map && std::hypot(g.x - l->pos.x, g.y - l->pos.y) < kSameGiver) {
                if (g.skill_id == button->skill_id) return;
                g.skill_id = button->skill_id;
                RequestSave();
                return;
            }
        }
        settings_.givers.push_back({map, l->pos.x, l->pos.y, button->skill_id});
        RequestSave();
        Replan();
    }

    struct BuffGiver {
        uint32_t agent_id = 0;
        pathing::Vec2 pos;
        BuffKind kind = BuffKind::Other;
        bool buff_first = false;
    };

    // The bounty and blessing givers worth a stop now, in an explorable area: by name or remembered,
    // seen or (Eye of the North, remembered) out of sight. Per kind the nearest one you lack the buff
    // of is the one to go to first; outside Eye of the North the others are left out. With your
    // markers only reputation buffs count (Sunspear, Lightbringer, Kurzick, Luxon, Eye of the North).
    [[nodiscard]] std::vector<BuffGiver> BuffGivers() const
    {
        std::vector<BuffGiver> out;
        pathing::Vec2 me;
        if (!settings_.buff_givers || GW::Map::GetInstanceType() != GW::Constants::InstanceType::Explorable || !PlayerPos(&me)) return out;
        const uint32_t me_id = GW::Agents::GetControlledCharacterId();
        auto known_at = [&](pathing::Vec2 p) -> const KnownGiver* {
            for (const auto& g : settings_.givers)
                if (g.map_id == map_ && std::hypot(g.x - p.x, g.y - p.y) < kSameGiver) return &g;
            return nullptr;
        };
        auto skip = [&](uint32_t id) { return std::ranges::contains(talked_, id); };
        std::vector<std::pair<BuffGiver, uint32_t>> found;  // giver, skill (Other only)
        if (const auto* agents = GW::Agents::GetAgentArray()) {
            for (const GW::Agent* a : *agents) {
                const auto* l = a ? a->GetAsAgentLiving() : nullptr;
                if (!IsLiveNpc(l, me_id) || skip(l->agent_id)) continue;
                const pathing::Vec2 p{l->pos.x, l->pos.y};
                const KnownGiver* known = known_at(p);
                auto kind = KindOfName(game_text::AgentName(l->agent_id, game_text::kEnglish));
                if (!kind && known) kind = KindOfSkill(known->skill_id);
                if (!kind || (marker_mode_ && *kind == BuffKind::Other)) continue;
                found.push_back({{l->agent_id, p, *kind}, known ? known->skill_id : kNoSkill});
            }
        }
        // Remembered Eye of the North givers out of sight still count: each shrine pays out.
        for (size_t i = 0; i < settings_.givers.size(); ++i) {
            const auto& g = settings_.givers[i];
            if (g.map_id != map_ || KindOfSkill(g.skill_id) != BuffKind::EyeOfTheNorth) continue;
            const uint32_t id = kFarGiver | static_cast<uint32_t>(i);
            const bool seen = std::ranges::any_of(found, [&](const auto& f) {
                return std::hypot(f.first.pos.x - g.x, f.first.pos.y - g.y) < kSameGiver;
            });
            if (!seen && !skip(id)) found.push_back({{id, {g.x, g.y}, BuffKind::EyeOfTheNorth}, g.skill_id});
        }
        // Per kind (and per skill for Other): the nearest first when you lack the buff.
        std::vector<std::pair<BuffKind, uint32_t>> done;
        for (const auto& [giver, skill] : found) {
            const std::pair key{giver.kind, giver.kind == BuffKind::Other ? skill : kNoSkill};
            if (std::ranges::contains(done, key)) continue;
            done.push_back(key);
            const bool eotn = giver.kind == BuffKind::EyeOfTheNorth;
            const bool lack = !HasBuff(key.first, key.second);
            if (!eotn && !lack) continue;
            const BuffGiver* nearest = nullptr;
            float best = eotn ? std::numeric_limits<float>::max() : kBuffRange;
            for (const auto& [g, s] : found) {
                if (g.kind != key.first || (key.first == BuffKind::Other && s != key.second)) continue;
                if (const float d = std::hypot(g.pos.x - me.x, g.pos.y - me.y); d <= best) {
                    best = d;
                    nearest = &g;
                }
            }
            for (const auto& [g, s] : found) {
                if (g.kind != key.first || (key.first == BuffKind::Other && s != key.second)) continue;
                if (&g == nearest) out.push_back({g.agent_id, g.pos, g.kind, lack});
                else if (eotn) out.push_back({g.agent_id, g.pos, g.kind, false});
            }
        }
        return out;
    }

    // Quests whose marker the game has not sent yet (GWToolbox asks the same way).
    void QueueMarkerRequests()
    {
        requests_.clear();
        const auto* log = GW::QuestMgr::GetQuestLog();
        if (!log) return;
        for (const auto& q : *log) {
            if (!ValidMarker(q.marker)) requests_.push_back(static_cast<uint32_t>(q.quest_id));
        }
    }

    void PumpMarkerRequests(SteadyClock::time_point now)
    {
        if (requests_.empty() || now - last_request_ < kRequestGap || !sdk::GameplayAllowed()) return;
        last_request_ = now;
        const uint32_t id = requests_.front();
        requests_.pop_front();
        GW::GameThread::Enqueue([id] { GW::QuestMgr::RequestQuestInfoId(static_cast<GW::Constants::QuestID>(id), true); });
    }

    // --- Where things are -----------------------------------------------------------------------

    void RememberOrigin()
    {
        ImVec2 o;
        if (!mg::GamePosToWorldMap(0, 0, &o)) return;
        auto it = std::ranges::find(settings_.origins, map_, &MapOrigin::map_id);
        if (it == settings_.origins.end()) {
            settings_.origins.push_back({map_, o.x, o.y});
        }
        else if (std::abs(it->x - o.x) > 0.5f || std::abs(it->y - o.y) > 0.5f) {
            it->x = o.x;
            it->y = o.y;
        }
        else {
            return;
        }
        RequestSave();
    }

    const Outpost& OutpostOf(uint32_t map)
    {
        auto [it, added] = outposts_.try_emplace(map);
        if (added) it->second.ok = travel_api::OutpostFor(map, &it->second.id, &it->second.x, &it->second.y);
        return it->second;
    }

    eq::Place PlaceOf(uint32_t map, float game_x, float game_y)
    {
        eq::Place p;
        p.map = map;
        if (const auto* info = GW::Map::GetMapInfo(static_cast<GW::Constants::MapID>(map))) p.continent = static_cast<uint32_t>(info->continent);
        ImVec2 w;
        if (map == map_ && mg::GamePosToWorldMap(game_x, game_y, &w)) {
            p.has_world = true;
        }
        else if (const auto it = std::ranges::find(settings_.origins, map, &MapOrigin::map_id); it != settings_.origins.end()) {
            w = ImVec2(it->x + game_x / kGwinchesPerUnit, it->y - game_y / kGwinchesPerUnit);
            p.has_world = true;
        }
        else if (ImVec2 min, max; mg::WorldMapBounds(map, &min, &max)) {
            w = ImVec2((min.x + max.x) / 2, (min.y + max.y) / 2);  // somewhere in that area
            p.has_world = true;
        }
        if (p.has_world) {
            p.wx = w.x;
            p.wy = w.y;
        }
        AddOutpost(p);
        return p;
    }

    // A place given in world map coordinates (your markers).
    eq::Place PlaceAtWorld(uint32_t map, float wx, float wy)
    {
        eq::Place p;
        p.map = map;
        if (const auto* info = GW::Map::GetMapInfo(static_cast<GW::Constants::MapID>(map))) p.continent = static_cast<uint32_t>(info->continent);
        p.has_world = true;
        p.wx = wx;
        p.wy = wy;
        AddOutpost(p);
        return p;
    }

    void AddOutpost(eq::Place& p)
    {
        const auto& o = OutpostOf(p.map);
        if (!o.ok) return;
        p.has_outpost = true;
        p.outpost_is_map = o.id == p.map;
        p.ox = o.x;
        p.oy = o.y;
    }

    static bool PlayerPos(pathing::Vec2* pos, uint32_t* layer = nullptr)
    {
        const auto* me = GW::Agents::GetControlledCharacter();
        if (!me || !std::isfinite(me->pos.x) || !std::isfinite(me->pos.y)) return false;
        *pos = {me->pos.x, me->pos.y};
        if (layer) *layer = me->pos.zplane;
        return true;
    }

    eq::Place PlayerPlace()
    {
        pathing::Vec2 pos;
        if (PlayerPos(&pos)) return PlaceOf(map_, pos.x, pos.y);
        eq::Place p;
        p.map = map_;
        return p;
    }

    // Where a stop is now: quest givers may walk about.
    [[nodiscard]] static pathing::Vec2 LivePos(const Stop& s)
    {
        if (s.kind != StopKind::Quest && s.kind != StopKind::Marker && !(s.agent_id & kFarGiver)) {
            if (const auto* a = GW::Agents::GetAgentByID(s.agent_id); a && std::isfinite(a->pos.x)) return {a->pos.x, a->pos.y};
        }
        return s.marker;
    }

    // --- Planning -------------------------------------------------------------------------------

    void Collect()
    {
        ++plan_;
        stops_.clear();
        unmarked_.clear();
        on_hold_.clear();
        paths_.clear();
        measured_ = false;
        tried_paths_ = 0;
        if (marker_mode_) CollectMarkers();
        else CollectQuests();
        start_ = PlayerPlace();
        start_ok_ = PlayerPos(&start_pos_, &start_layer_);
        for (const auto& g : BuffGivers()) {
            Stop s;
            s.kind = StopKind::Buff;
            s.agent_id = g.agent_id;
            s.buff = g.kind;
            s.buff_first = g.buff_first;
            s.map = map_;
            s.marker = g.pos;
            s.place = PlaceOf(map_, g.pos.x, g.pos.y);
            stops_.push_back(std::move(s));
        }
    }

    void CollectMarkers()
    {
        for (const auto& m : open_markers_) {
            Stop s;
            s.kind = StopKind::Marker;
            s.marker_id = m.id;
            s.map = m.map_id;
            s.skill_id = m.skill_id;
            s.items = m.items;
            s.boss = m.boss;
            if (float gx = 0, gy = 0; m.map_id == map_ && mg::WorldMapToGamePos(ImVec2(m.wx, m.wy), &gx, &gy)) s.marker = {gx, gy};
            s.place = PlaceAtWorld(m.map_id, m.wx, m.wy);
            const auto& o = OutpostOf(m.map_id);
            s.outpost = o.ok ? o.id : 0;
            stops_.push_back(std::move(s));
        }
    }

    [[nodiscard]] bool IsHeld(const Stop& s) const
    {
        return std::ranges::any_of(held_, [&](const Held& h) {
            return h.quest_id == s.quest_id && !s.completed && std::hypot(h.marker.x - s.marker.x, h.marker.y - s.marker.y) < kSameMarker;
        });
    }

    // Zaishen dailies only count for the route when no normal or main quest is left in the log.
    static bool IsZaishenQuest(const GW::Quest& q)
    {
        const std::string name = q.name ? game_text::Decode(q.name) : std::string();
        return name.find("Zaishen") != std::string::npos || IsZaishenQuestToday(name) ||
               (q.location && game_text::Decode(q.location, game_text::kEnglish).find("Zaishen") != std::string::npos);
    }

    void CollectQuests()
    {
        if (const auto* log = GW::QuestMgr::GetQuestLog()) {
            const bool other_quests = std::ranges::any_of(*log, [](const GW::Quest& q) { return !IsZaishenQuest(q); });
            for (const auto& q : *log) {
                if (other_quests && IsZaishenQuest(q)) continue;
                Stop s;
                s.quest_id = static_cast<uint32_t>(q.quest_id);
                if (q.name) s.name = q.name;
                s.map = static_cast<uint32_t>(q.map_to);
                s.completed = (q.log_state & 0x2) != 0;
                if (!ValidMarker(q.marker) || s.map == 0) {
                    unmarked_.push_back(std::move(s));
                    continue;
                }
                s.marker = {q.marker.x, q.marker.y};
                s.place = PlaceOf(s.map, s.marker.x, s.marker.y);
                const auto& o = OutpostOf(s.map);
                s.outpost = o.ok ? o.id : 0;
                if (IsHeld(s)) {
                    on_hold_.push_back(std::move(s));
                    continue;
                }
                stops_.push_back(std::move(s));
            }
        }
        // A hold ends when its quest is gone or has moved on to another step.
        std::erase_if(held_, [&](const Held& h) {
            return std::ranges::none_of(on_hold_, [&](const Stop& s) { return s.quest_id == h.quest_id; });
        });
        if (settings_.include_givers) {
            const uint32_t me = GW::Agents::GetControlledCharacterId();
            if (const auto* agents = GW::Agents::GetAgentArray()) {
                for (const GW::Agent* a : *agents) {
                    const auto* l = a ? a->GetAsAgentLiving() : nullptr;
                    if (!IsQuestGiver(l, me) || std::ranges::find(talked_, l->agent_id) != talked_.end()) continue;
                    Stop s;
                    s.kind = StopKind::Giver;
                    s.agent_id = l->agent_id;
                    s.map = map_;
                    s.marker = {l->pos.x, l->pos.y};
                    s.place = PlaceOf(map_, s.marker.x, s.marker.y);
                    stops_.push_back(std::move(s));
                }
            }
        }
    }

    [[nodiscard]] eq::CostParams Params() const
    {
        eq::CostParams p;
        p.run_speed = kRunSpeed / kGwinchesPerUnit;
        p.travel_seconds = settings_.travel_seconds;
        return p;
    }

    // Index 0 is you, 1..n the stops.
    [[nodiscard]] const eq::Place& PlaceAt(size_t i) const { return i == 0 ? start_ : stops_[i - 1].place; }

    [[nodiscard]] eq::Leg LegBetween(size_t i, size_t j) const
    {
        const float path = measured_ && i < paths_.size() && j < paths_[i].size() ? paths_[i][j] : -1.0f;
        return eq::LegCost(PlaceAt(i), PlaceAt(j), path, Params());
    }

    [[nodiscard]] static StopKey KeyOf(const Stop& s)
    {
        if (s.kind == StopKind::Marker) return {StopKind::Marker, s.marker_id};
        return s.kind == StopKind::Quest ? StopKey{StopKind::Quest, s.quest_id} : StopKey{s.kind, s.agent_id};
    }

    void Order()
    {
        order_.clear();
        legs_.clear();
        total_ = 0;
        const size_t n = stops_.size();
        if (n == 0) {
            world_markers::SetNext(0);
            return;
        }
        eq::Matrix cost(n + 1, std::vector<float>(n + 1, 0.0f));
        for (size_t i = 0; i <= n; ++i)
            for (size_t j = 0; j <= n; ++j)
                if (i != j) cost[i][j] = LegBetween(i, j).seconds;
        std::vector<eq::Role> role(n + 1, eq::Role::Quest);
        for (size_t i = 0; i < n; ++i) {
            role[i + 1] = stops_[i].kind == StopKind::Giver  ? eq::Role::Giver
                          : stops_[i].kind == StopKind::Buff ? (stops_[i].buff_first ? eq::Role::Buff : eq::Role::Local)
                          : stops_[i].kind == StopKind::Marker ? eq::Role::Quest
                          : stops_[i].map == map_            ? eq::Role::Local
                                                             : eq::Role::Quest;
            // A finished quest whose reward NPC is right here: hand it in before anything else.
            if (stops_[i].kind == StopKind::Quest && stops_[i].completed && stops_[i].map == map_ &&
                cost[0][i + 1] <= kTurnInNear)
                role[i + 1] = eq::Role::TurnIn;
        }

        // Where you were going: the last plan's first stop, else the active quest.
        std::optional<size_t> heading;
        const auto active = static_cast<uint32_t>(GW::QuestMgr::GetActiveQuestId());
        for (size_t i = 0; i < n; ++i) {
            if (heading_ && KeyOf(stops_[i]) == *heading_) heading = i + 1;
        }
        for (size_t i = 0; i < n && !heading; ++i) {
            if (stops_[i].kind == StopKind::Quest && stops_[i].quest_id == active) heading = i + 1;
        }
        eq::PlanOptions options;
        options.givers_first = GW::Map::GetInstanceType() == GW::Constants::InstanceType::Outpost;
        options.max_detour = settings_.giver_detour;
        options.nearest_first = marker_mode_;
        options.near_first = kTurnInNear;
        order_ = eq::PlanRoute(cost, role, heading, options);
        size_t prev = 0;
        for (const size_t k : order_) {
            legs_.push_back(LegBetween(prev, k));
            if (legs_.back().seconds < eq::kUnreachable) total_ += legs_.back().seconds;
            prev = k;
        }
        uint32_t next_marker = 0;
        for (const size_t k : order_) {
            if (stops_[k - 1].kind == StopKind::Marker) {
                next_marker = stops_[k - 1].marker_id;
                break;
            }
        }
        world_markers::SetNext(next_marker);
        heading_.reset();
        if (const Stop* next = Next()) {
            heading_ = KeyOf(*next);
            if (settings_.auto_activate && next->kind == StopKind::Quest) Activate(next->quest_id);
        }
    }

    static void Activate(uint32_t quest_id)
    {
        if (!sdk::GameplayAllowed() || static_cast<uint32_t>(GW::QuestMgr::GetActiveQuestId()) == quest_id) return;
        GW::GameThread::Enqueue([quest_id] { GW::QuestMgr::SetActiveQuestId(static_cast<GW::Constants::QuestID>(quest_id)); });
    }

    static void Target(uint32_t agent_id)
    {
        if (!sdk::GameplayAllowed()) return;
        GW::GameThread::Enqueue([agent_id] { GW::Agents::ChangeTarget(agent_id); });
    }

    [[nodiscard]] const Stop* Next() const { return order_.empty() ? nullptr : &stops_[order_.front() - 1]; }

    // Walkable path lengths between you and the stops on this map, measured once per plan on a
    // worker as soon as the map's graph is ready; then the plan is ordered again with them.
    void MeasurePaths()
    {
        if (job_.valid() && job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            PathResult r;
            try {
                r = job_.get();
            }
            catch (const std::exception& e) {
                sdk::Log(sdk::LogLevel::Warn, id_, "path measurement failed: {}", e.what());
            }
            if (r.plan == plan_ && !r.gwinches.empty()) {
                paths_ = std::move(r.gwinches);
                measured_ = true;
                Order();
            }
        }
        if (measured_ || job_.valid() || tried_paths_ == plan_ || !start_ok_) return;
        if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Explorable) return;
        std::vector<size_t> index{0};
        for (size_t i = 0; i < stops_.size() && index.size() <= kMaxPathStops; ++i) {
            if (stops_[i].map == map_) index.push_back(i + 1);
        }
        if (index.size() < 2) {
            tried_paths_ = plan_;
            return;
        }
        auto graph = quest_route::CurrentGraph();
        if (!graph) return;  // still building
        tried_paths_ = plan_;
        std::vector<pathing::Vec2> points;
        std::vector<uint32_t> layers;
        for (const size_t i : index) {
            points.push_back(i == 0 ? start_pos_ : stops_[i - 1].marker);
            layers.push_back(i == 0 ? start_layer_ : 0);
        }
        job_ = std::async(std::launch::async, [graph = std::move(graph), points = std::move(points), layers = std::move(layers),
                                               index = std::move(index), n = stops_.size(), plan = plan_,
                                               blocked = quest_route::BlockedLayers()] {
            PathResult r{plan, std::vector<std::vector<float>>(n + 1, std::vector<float>(n + 1, -1.0f))};
            for (size_t a = 0; a < points.size(); ++a) {
                for (size_t b = 0; b < points.size(); ++b) {
                    if (a == b) continue;
                    const auto path = graph->Search(points[a], layers[a], points[b], blocked);
                    if (path.status == pathing::Status::Ok) r.gwinches[index[a]][index[b]] = path.cost;
                }
            }
            return r;
        });
    }

    // --- Missions: record the run, guide along the best one ---------------------------------------

    void ReadObjectives()
    {
        objectives_.clear();
        const auto* w = GW::GetWorldContext();
        if (!w) return;
        std::vector<eq::Objective> plain;
        for (const auto& o : w->mission_objectives) {
            if (!o.enc_str) continue;
            ObjectiveView v{o.objective_id, (o.type & kObjectiveBullet) != 0, (o.type & kObjectiveCompleted) != 0, false, o.enc_str};
            plain.push_back({v.id, v.bullet, v.completed, game_text::Decode(v.text, game_text::kEnglish)});
            objectives_.push_back(std::move(v));
        }
        const auto bonus = eq::BonusFlags(plain);
        for (size_t i = 0; i < objectives_.size(); ++i) objectives_[i].bonus = bonus[i];
    }

    void Record()
    {
        pathing::Vec2 me;
        if (!PlayerPos(&me)) return;
        if (run_.map != map_) {
            run_ = {};
            run_.map = map_;
            progress_ = 0;
            for (const auto& o : objectives_) run_.completed[o.id] = o.completed;  // done before we came
        }
        eq::AppendTrail(run_.trail, {me.x, me.y}, kTrailSpacing);
        bool all_bonus = true;
        run_.any_bonus = false;
        for (const auto& o : objectives_) {
            if (!o.bullet) continue;
            if (o.bonus) {
                run_.any_bonus = true;
                all_bonus &= o.completed;
            }
            bool& was = run_.completed[o.id];
            if (o.completed && !was) {
                eq::AppendTrail(run_.trail, {me.x, me.y}, 0.0f);
                run_.points.push_back({o.id, static_cast<uint32_t>(run_.trail.size() - 1), me.x, me.y, o.bonus});
            }
            was = o.completed;
        }
        run_.bonus_done = run_.any_bonus && all_bonus;
    }

    // Keeps the run when it is better than the one recorded: the bonus first, then more objectives.
    void FinishRun()
    {
        if (run_.map == 0) return;
        Run run = std::move(run_);
        run_ = {};
        if (run.trail.size() < kMinTrail || run.points.empty()) return;
        auto it = std::ranges::find(settings_.missions, run.map, &MissionGuide::map_id);
        const bool better = it == settings_.missions.end() || (run.bonus_done && !it->bonus_done) ||
                            (run.bonus_done == it->bonus_done && run.points.size() > it->points.size());
        if (!better) return;
        MissionGuide g{run.map, run.bonus_done, std::move(run.trail), std::move(run.points)};
        if (it == settings_.missions.end()) settings_.missions.push_back(std::move(g));
        else *it = std::move(g);
        sdk::Toast(sdk::LogLevel::Info, TRF("easyQuest recorded {}{}: the next run is guided.", game_text::MapName(run.map),
                                                    run.bonus_done ? TR(" with the bonus") : ""));
        RequestSave();
    }

    [[nodiscard]] const MissionGuide* Guide() const
    {
        const auto it = std::ranges::find(settings_.missions, map_, &MissionGuide::map_id);
        return it == settings_.missions.end() ? nullptr : &*it;
    }

    [[nodiscard]] const ObjectiveView* FindObjective(uint32_t id) const
    {
        const auto it = std::ranges::find(objectives_, id, &ObjectiveView::id);
        return it == objectives_.end() ? nullptr : &*it;
    }

    // A place in the mission worth going to. Recorded: where an objective of the best run was done
    // (an objective not shown yet counts as open: bonus objectives often appear only when you get
    // there). Marker: the mission quest's marker. Npc: someone with a "!" (bonus givers, allies with
    // a task). Enemy: when nothing else is known, the nearest foe of an objective still open.
    enum class GoalKind { Recorded, Marker, Npc, Enemy };

    struct MissionGoal {
        GoalKind kind = GoalKind::Recorded;
        uint32_t id = 0;  // objective id (Recorded) or agent id (Npc, Enemy)
        pathing::Vec2 pos;
        bool bonus = false;
        std::string title;
        std::string what;
        const GuidePoint* point = nullptr;
    };

    struct GoalKey {
        GoalKind kind = GoalKind::Recorded;
        uint32_t id = 0;
        bool operator==(const GoalKey&) const = default;
    };

    [[nodiscard]] std::string FirstOpenObjective(bool bonus) const
    {
        for (const auto& o : objectives_)
            if (o.bullet && !o.completed && o.bonus == bonus) return (bonus ? "Bonus: " : "") + ObjectiveText(o.id);
        return {};
    }

    [[nodiscard]] std::vector<MissionGoal> MissionGoals(pathing::Vec2 me) const
    {
        std::vector<MissionGoal> goals;
        if (const auto* guide = Guide()) {
            for (const auto& p : guide->points) {
                const auto* o = FindObjective(p.objective_id);
                if (o && o->completed) continue;
                goals.push_back({GoalKind::Recorded, p.objective_id, {p.x, p.y}, p.bonus,
                                 (p.bonus ? TR("Bonus: ") : "") + ObjectiveText(p.objective_id), TR("Follow the recorded run"), &p});
            }
        }
        if (pathing::Vec2 m; quest_route::QuestMarker(&m)) {
            auto title = FirstOpenObjective(false);
            goals.push_back({GoalKind::Marker, 0, m, false, title.empty() ? std::string("Mission marker") : std::move(title),
                             "Follow the path to the mission marker"});
        }
        const uint32_t self = GW::Agents::GetControlledCharacterId();
        const auto* agents = GW::Agents::GetAgentArray();
        if (agents) {
            for (const GW::Agent* a : *agents) {
                const auto* l = a ? a->GetAsAgentLiving() : nullptr;
                if (!IsQuestGiver(l, self)) continue;
                const auto& name = game_text::AgentName(l->agent_id);
                goals.push_back({GoalKind::Npc, l->agent_id, {l->pos.x, l->pos.y}, false, name.empty() ? std::string("Someone with a task") : name,
                                 "Talk to them (often the bonus)"});
            }
        }
        if (!goals.empty() || !agents) return goals;
        // Nothing known: the nearest foe, for whichever objective is still open (bonus first when it is the only one).
        auto title = FirstOpenObjective(false);
        if (title.empty()) title = FirstOpenObjective(true);
        if (title.empty()) return goals;
        const GW::AgentLiving* nearest = nullptr;
        float best = kEnemyRange;
        for (const GW::Agent* a : *agents) {
            const auto* l = a ? a->GetAsAgentLiving() : nullptr;
            if (!l || l->allegiance != GW::Constants::Allegiance::Enemy || !l->GetIsAlive() || !std::isfinite(l->pos.x)) continue;
            if (const float d = std::hypot(l->pos.x - me.x, l->pos.y - me.y); d < best) {
                best = d;
                nearest = l;
            }
        }
        if (nearest) {
            const auto& name = game_text::AgentName(nearest->agent_id);
            goals.push_back({GoalKind::Enemy, nearest->agent_id, {nearest->pos.x, nearest->pos.y}, false, std::move(title),
                             name.empty() ? std::string(TR("Nearest foe")) : TR("Nearest foe: ") + name});
        }
        return goals;
    }

    [[nodiscard]] std::string ObjectiveText(uint32_t id) const
    {
        if (const auto* o = FindObjective(id); o && !o->text.empty()) {
            if (const auto& t = game_text::Decode(o->text); !t.empty()) return t;
        }
        return TRF("Objective {}", id);
    }

    // --- The way to the next stop, live -----------------------------------------------------------

    struct Guidance {
        bool ok = false;
        std::string title;
        std::string what;       // where to go
        float seconds = eq::kUnreachable;
        bool has_dir = false;
        float dx = 0, dy = 0;   // game coordinates
        bool arrived = false;
        std::string after;      // the rest of the route
    };

    // Distance and first direction along the quest path when it leads to `goal`, else the straight line.
    static void PathTo(pathing::Vec2 me, pathing::Vec2 goal, Guidance& g)
    {
        const auto& route = quest_route::Get();
        const bool on_route = route.state == quest_route::State::Ready && route.has_goal && route.points.size() >= 2 &&
                              std::hypot(route.goal.x - goal.x, route.goal.y - goal.y) < 10.0f;
        float dist = 0;
        if (on_route) {
            for (size_t i = 1; i < route.points.size(); ++i)
                dist += std::hypot(route.points[i].x - route.points[i - 1].x, route.points[i].y - route.points[i - 1].y);
            g.dx = route.points[1].x - route.points[0].x;
            g.dy = route.points[1].y - route.points[0].y;
        }
        else {
            dist = std::hypot(goal.x - me.x, goal.y - me.y);
            g.dx = goal.x - me.x;
            g.dy = goal.y - me.y;
        }
        g.has_dir = true;
        g.seconds = dist / kRunSpeed;
        g.arrived = dist < kArrived;
    }

    // Walkable way from you to `goal` on this map, searched on a worker and again when you or the
    // goal moved; until it is there, the straight line.
    void WayTo(pathing::Vec2 me, uint32_t layer, pathing::Vec2 goal, Guidance& g)
    {
        const auto& route = quest_route::Get();
        if (route.state == quest_route::State::Ready && route.has_goal && route.points.size() >= 2 &&
            std::hypot(route.goal.x - goal.x, route.goal.y - goal.y) < 10.0f) {
            PathTo(me, goal, g);
            return;
        }
        const auto now = SteadyClock::now();
        if (goal_job_.valid() && goal_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            pathing::Path p;
            try {
                p = goal_job_.get();
            }
            catch (const std::exception& e) {
                sdk::Log(sdk::LogLevel::Warn, id_, "mission path failed: {}", e.what());
            }
            if (goal_job_map_ == map_ && p.status == pathing::Status::Ok && p.points.size() >= 2) goal_path_ = std::move(p.points);
            else goal_path_.clear();
            goal_path_for_ = goal_job_for_;
        }
        const bool stale = goal_path_.empty() || std::hypot(goal_path_for_.x - goal.x, goal_path_for_.y - goal.y) > 100.0f ||
                           std::hypot(goal_path_.front().x - me.x, goal_path_.front().y - me.y) > 300.0f;
        if (stale && !goal_job_.valid() && now - goal_job_at_ >= kGoalPathGap) {
            if (auto graph = quest_route::CurrentGraph()) {
                goal_job_at_ = now;
                goal_job_for_ = goal;
                goal_job_map_ = map_;
                goal_job_ = std::async(std::launch::async, [graph = std::move(graph), me, layer, goal, blocked = quest_route::BlockedLayers()] {
                    return graph->Search(me, layer, goal, blocked);
                });
            }
        }
        const bool usable = !goal_path_.empty() && std::hypot(goal_path_for_.x - goal.x, goal_path_for_.y - goal.y) <= 100.0f &&
                            std::hypot(goal_path_.front().x - me.x, goal_path_.front().y - me.y) <= 600.0f;
        if (!usable) {
            PathTo(me, goal, g);  // straight line
            return;
        }
        // Head for the first path point a little ahead of you; the rest of the path is the distance.
        size_t k = 1;
        while (k + 1 < goal_path_.size() && std::hypot(goal_path_[k].x - me.x, goal_path_[k].y - me.y) < 150.0f) ++k;
        float dist = std::hypot(goal_path_[k].x - me.x, goal_path_[k].y - me.y);
        for (size_t i = k + 1; i < goal_path_.size(); ++i)
            dist += std::hypot(goal_path_[i].x - goal_path_[i - 1].x, goal_path_[i].y - goal_path_[i - 1].y);
        g.has_dir = true;
        g.dx = goal_path_[k].x - me.x;
        g.dy = goal_path_[k].y - me.y;
        g.seconds = dist / kRunSpeed;
        g.arrived = std::hypot(goal.x - me.x, goal.y - me.y) < kArrived;
    }

    Guidance QuestGuidance()
    {
        Guidance g;
        const Stop* next = Next();
        if (!next) return g;
        g.ok = true;
        g.title = StopName(*next);
        pathing::Vec2 me;
        uint32_t layer = 0;
        const bool have_me = PlayerPos(&me, &layer);
        {
            // The map lines (route, minimap, world map) lead to the same stop the widget points at.
            quest_route::Guide guide;
            if (next->map == map_ && have_me) {
                guide.has_game = true;
                guide.game = next->kind == StopKind::Marker ? next->marker : LivePos(*next);
            }
            else if (next->place.has_world) {
                guide.has_world = true;
                guide.wx = next->place.wx;
                guide.wy = next->place.wy;
            }
            quest_route::SetGuide(guide);
        }
        if (next->map == map_ && have_me && next->kind == StopKind::Marker) {
            WayTo(me, layer, next->marker, g);
            g.arrived = std::hypot(next->marker.x - me.x, next->marker.y - me.y) < kMarkerReached;
            g.what = g.arrived ? TR("Here: your marker") : TR("Follow the way to your marker");
        }
        else if (next->map == map_ && have_me) {
            PathTo(me, LivePos(*next), g);
            if (next->kind == StopKind::Giver) g.what = g.arrived ? TR("Talk to the quest giver") : TR("Go to the quest giver");
            else if (next->kind == StopKind::Buff) g.what = g.arrived ? TRF("Talk to them: take the {}", BuffText(next->buff)) : TRF("Go there for the {}", BuffText(next->buff));
            else g.what = g.arrived ? TR("Arrived: waiting for the quest to update") : TR("Follow the path on the map");
        }
        else {
            const auto here = PlayerPlace();
            const auto leg = eq::LegCost(here, next->place, -1.0f, Params());
            g.seconds = leg.seconds;
            switch (leg.kind) {
            case eq::LegKind::Walk:
                g.what = TRF("Walk to {}", game_text::MapName(next->map));
                if (here.has_world && next->place.has_world) {
                    g.has_dir = true;
                    g.dx = next->place.wx - here.wx;
                    g.dy = -(next->place.wy - here.wy);  // world map y points south
                }
                break;
            case eq::LegKind::Travel: g.what = TRF("Travel to {}", game_text::MapName(next->outpost)); break;
            case eq::LegKind::SameMap: g.what = TR("Follow the path on the map"); break;
            case eq::LegKind::Unknown: g.what = TRF("Go to {}", game_text::MapName(next->map)); break;
            }
        }
        if (order_.size() > 1) {
            float rest = 0;
            for (size_t k = 1; k < legs_.size(); ++k)
                if (legs_[k].seconds < eq::kUnreachable) rest += legs_[k].seconds;
            g.after = std::format("then {} more stops, ~{} in all", order_.size() - 1,
                                  FormatTime((g.seconds < eq::kUnreachable ? g.seconds : 0) + rest));
        }
        return g;
    }

    // Picks the nearest open goal (objectives and bonus alike) and the way to it. Called every frame.
    Guidance MissionGuidance()
    {
        Guidance g;
        pathing::Vec2 me;
        uint32_t layer = 0;
        if (!PlayerPos(&me, &layer)) return g;
        const auto goals = MissionGoals(me);
        std::vector<float> dist;
        std::optional<size_t> current;
        for (size_t i = 0; i < goals.size(); ++i) {
            dist.push_back(std::hypot(goals[i].pos.x - me.x, goals[i].pos.y - me.y));
            if (goal_key_ && GoalKey{goals[i].kind, goals[i].id} == *goal_key_) current = i;
        }
        const auto pick = eq::NearestGoal(dist, current);
        if (!pick) {
            goal_key_.reset();
            // Nothing to point at: name the open objective and record the run for the next one.
            g.title = FirstOpenObjective(false);
            if (g.title.empty()) g.title = FirstOpenObjective(true);
            g.ok = !g.title.empty();
            g.what = "Recording this run for the next one";
            return g;
        }
        const MissionGoal& goal = goals[*pick];
        goal_key_ = GoalKey{goal.kind, goal.id};
        g.ok = true;
        g.title = goal.title;
        g.what = goal.what;
        const auto* guide = Guide();
        // A recorded objective ahead of you on the recorded run: follow the trail, it knows the way.
        if (goal.point && guide && !guide->trail.empty() && goal.point->trail_index > progress_) {
            const auto& trail = guide->trail;
            const size_t until = goal.point->trail_index;
            progress_ = eq::TrailProgress(trail, {me.x, me.y}, std::min<size_t>(progress_, until));
            const auto& at = trail[std::min<size_t>(progress_, trail.size() - 1)];
            if (std::hypot(at.x - me.x, at.y - me.y) < kTrailLeave) {
                const auto ahead = eq::TrailAhead(trail, progress_, kTrailLookahead, until);
                g.has_dir = true;
                g.dx = ahead.x - me.x;
                g.dy = ahead.y - me.y;
                g.seconds = (std::hypot(at.x - me.x, at.y - me.y) + eq::TrailLength(trail, progress_, until)) / kRunSpeed;
                g.arrived = std::hypot(goal.pos.x - me.x, goal.pos.y - me.y) < kArrived;
            }
            else {
                WayTo(me, layer, goal.pos, g);
            }
        }
        else {
            if (guide && !guide->trail.empty()) progress_ = eq::TrailProgress(guide->trail, {me.x, me.y}, progress_);
            WayTo(me, layer, goal.pos, g);
        }
        if (g.arrived) {
            g.what = goal.kind == GoalKind::Npc     ? TR("Here: talk to them")
                     : goal.kind == GoalKind::Enemy ? TR("Here: fight")
                                                    : TR("Here: do the objective");
        }
        size_t left = 0, bonus = 0;
        for (size_t i = 0; i < goals.size(); ++i) {
            if (i == *pick || goals[i].kind == GoalKind::Enemy) continue;
            ++left;
            if (goals[i].bonus) ++bonus;
        }
        if (left) g.after = bonus ? std::format("then {} more ({} bonus), nearest first", left, bonus) : std::format("then {} more, nearest first", left);
        return g;
    }

    [[nodiscard]] static std::string BuffText(BuffKind k)
    {
        switch (k) {
        case BuffKind::Sunspear: return TR("Sunspear bounty");
        case BuffKind::Lightbringer: return TR("Lightbringer bounty");
        case BuffKind::Kurzick: return TR("Kurzick blessing");
        case BuffKind::Luxon: return TR("Luxon blessing");
        case BuffKind::EyeOfTheNorth: return TR("reputation blessing");
        case BuffKind::Other: break;
        }
        return TR("blessing");
    }

    [[nodiscard]] static std::string StopName(const Stop& s)
    {
        if (s.kind == StopKind::Marker) {
            if (s.skill_id) {
                const auto& skill = game_text::SkillName(s.skill_id);
                return "Elite: " + (skill.empty() ? std::string("skill") : skill);
            }
            if (!s.items.empty()) return s.items;
            if (!s.boss.empty()) return s.boss;
            return TRF("Marker in {}", game_text::MapName(s.map));
        }
        if (s.kind != StopKind::Quest) {
            const auto& n = game_text::AgentName(s.agent_id);
            if (!n.empty()) return n;
            return s.kind == StopKind::Buff ? TRF("Giver of the {}", BuffText(s.buff)) : std::string(TR("Quest giver"));
        }
        if (!s.name.empty()) {
            if (const auto& n = game_text::Decode(s.name); !n.empty()) {
                if (n.find("Zaishen") == std::string::npos && IsZaishenQuestToday(n)) return TRF("Zaishen: {}", n);
                return n;
            }
        }
        return TRF("Quest {}", s.quest_id);
    }

    // An arrow in camera space: up is where the camera looks.
    static void DrawArrow(ImDrawList* d, ImVec2 center, float radius, float dx, float dy, ImU32 col)
    {
        const float rel = std::atan2(dy, dx) - GW::CameraMgr::GetYaw();
        const ImVec2 dir(-std::sin(rel), -std::cos(rel));
        const ImVec2 side(-dir.y, dir.x);
        const ImVec2 tip(center.x + dir.x * radius, center.y + dir.y * radius);
        const ImVec2 back(center.x - dir.x * radius * 0.45f, center.y - dir.y * radius * 0.45f);
        const ImVec2 l(center.x - dir.x * radius * 0.8f + side.x * radius * 0.7f, center.y - dir.y * radius * 0.8f + side.y * radius * 0.7f);
        const ImVec2 r(center.x - dir.x * radius * 0.8f - side.x * radius * 0.7f, center.y - dir.y * radius * 0.8f - side.y * radius * 0.7f);
        constexpr ImU32 shadow = IM_COL32(0, 0, 0, 180);
        d->AddTriangleFilled(tip, l, back, col);
        d->AddTriangleFilled(tip, back, r, col);
        const std::array outline{tip, l, back, r};
        d->AddPolyline(outline.data(), static_cast<int>(outline.size()), shadow, 1.5f, ImDrawFlags_Closed);
    }

    void DrawNavi()
    {
        if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading) return;
        const auto g = in_mission_ ? MissionGuidance() : QuestGuidance();
        if (!g.ok) return;
        const auto* vp = ImGui::GetMainViewport();
        if (sdk::BeginWidget("easyQuest navigation##gwr", ImVec2(vp->Size.x / 2 - 150.0f, 90.0f))) {
            const float size = settings_.navi_size;
            const float box = size * 2.4f;
            const ImVec2 at = ImGui::GetCursorScreenPos();
            auto* d = ImGui::GetWindowDrawList();
            const ImVec2 c(at.x + box / 2, at.y + box / 2);
            if (g.arrived) d->AddCircleFilled(c, box * 0.3f, ui::color::Success);
            else if (g.has_dir) DrawArrow(d, c, box * 0.42f, g.dx, g.dy, ui::color::Accent);
            else d->AddCircle(c, box * 0.3f, ui::color::Accent, 0, 3.0f);
            ImGui::Dummy(ImVec2(box, box));
            ImGui::SameLine();
            ImGui::BeginGroup();
            sdk::OutlinedText(sdk::Host().font_bold, size, ui::color::Text, g.title.c_str());
            const auto line = g.seconds < eq::kUnreachable ? std::format("{}  ~{}", g.what, FormatTime(g.seconds)) : g.what;
            sdk::OutlinedText(sdk::Host().font_regular, size * 0.75f, ui::color::TextSecondary, line.c_str());
            if (!g.after.empty()) sdk::OutlinedText(sdk::Host().font_regular, size * 0.7f, ui::color::TextMuted, g.after.c_str());
            ImGui::EndGroup();
        }
        sdk::EndWidget();
    }

    // --- Window ---------------------------------------------------------------------------------

    static const char* LegText(eq::LegKind k)
    {
        switch (k) {
        case eq::LegKind::SameMap: return "on the map";
        case eq::LegKind::Walk: return "walk";
        case eq::LegKind::Travel: return "travel";
        case eq::LegKind::Unknown: break;
        }
        return "?";
    }

    // --- Quest overview -----------------------------------------------------------------------------

    enum Tab : int { kTabProphecies, kTabFactions, kTabNightfall, kTabEotn, kTabZaishen, kTabGeneral, kQuestTabs };

    struct OverviewRow {
        uint32_t id = 0;
        std::string name;
        const quest_wiki_data::QuestPage* wiki = nullptr;  // the quest's wiki page, once its name is known
        uint32_t map = 0;     // where the current step is (else where the quest was given)
        uint32_t region = 0;  // GW::Region of that map
        int tab = kTabGeneral;
        bool primary = false;
        bool completed = false;
        int zaishen_type = -1;  // Zaishen quests: 0 Mission, 1 Bounty, 2 Combat, 3 Vanquish
    };

    static const char* TabName(int tab)
    {
        switch (tab) {
        case kTabProphecies: return TR("Prophecies");
        case kTabFactions: return TR("Factions");
        case kTabNightfall: return TR("Nightfall");
        case kTabEotn: return TR("Eye of the North");
        case kTabZaishen: return TR("Zaishen");
        default: return TR("General");
        }
    }

    static const char* ZaishenTypeName(int type)
    {
        switch (type) {
        case 0: return TR("Zaishen Mission");
        case 1: return TR("Zaishen Bounty");
        case 2: return TR("Zaishen Combat");
        case 3: return TR("Zaishen Vanquish");
        default: return TR("Zaishen");
        }
    }

    static const char* RegionName(uint32_t region)
    {
        switch (region) {
        case GW::Region_Presearing: return TR("Pre-Searing");
        case GW::Region_Ascalon: return TR("Ascalon");
        case GW::Region_NorthernShiverpeaks: return TR("Northern Shiverpeaks");
        case GW::Region_Kryta: return TR("Kryta");
        case GW::Region_Maguuma: return TR("Maguuma Jungle");
        case GW::Region_CrystalDesert: return TR("Crystal Desert");
        case GW::Region_FissureOfWoe: return TR("Fissure of Woe");
        case GW::Region_ShingJea: return TR("Shing Jea Island");
        case GW::Region_Kaineng: return TR("Kaineng City");
        case GW::Region_Kurzick: return TR("Echovald Forest");
        case GW::Region_Luxon: return TR("Jade Sea");
        case GW::Region_Istan: return TR("Istan");
        case GW::Region_Kourna: return TR("Kourna");
        case GW::Region_Vaabi: return TR("Vabbi");
        case GW::Region_Desolation: return TR("The Desolation");
        case GW::Region_DomainOfAnguish: return TR("Domain of Anguish");
        case GW::Region_TarnishedCoast: return TR("Tarnished Coast");
        case GW::Region_DepthsOfTyria: return TR("Depths of Tyria");
        case GW::Region_FarShiverpeaks: return TR("Far Shiverpeaks");
        case GW::Region_CharrHomelands: return TR("Charr Homelands");
        case GW::Region_BattleIslands: return TR("Battle Isles");
        default: return TR("Other regions");
        }
    }

    // The order of a campaign's regions on its tab; regions not listed follow in game order.
    static std::span<const uint32_t> RegionOrder(int tab)
    {
        static constexpr uint32_t kP[] = {GW::Region_Presearing, GW::Region_Ascalon, GW::Region_NorthernShiverpeaks, GW::Region_Kryta,
                                          GW::Region_Maguuma, GW::Region_CrystalDesert};
        static constexpr uint32_t kF[] = {GW::Region_ShingJea, GW::Region_Kaineng, GW::Region_Kurzick, GW::Region_Luxon};
        static constexpr uint32_t kN[] = {GW::Region_Istan, GW::Region_Kourna, GW::Region_Vaabi, GW::Region_Desolation};
        static constexpr uint32_t kE[] = {GW::Region_DepthsOfTyria, GW::Region_FarShiverpeaks, GW::Region_CharrHomelands,
                                          GW::Region_TarnishedCoast, GW::Region_BattleIslands};
        switch (tab) {
        case kTabProphecies: return kP;
        case kTabFactions: return kF;
        case kTabNightfall: return kN;
        case kTabEotn: return kE;
        default: return {};
        }
    }

    static std::string Lower(std::string_view s)
    {
        std::string out(s);
        std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return out;
    }

    // The quest's page in the wiki data: by its English name (variants of one name, such as the
    // profession versions of a quest, by the id), else by the id alone.
    static const quest_wiki_data::QuestPage* WikiPageOf(uint32_t id, const std::string& english)
    {
        using quest_wiki_data::kQuestPages;
        static const auto by_name = [] {
            std::unordered_map<std::string, std::vector<const quest_wiki_data::QuestPage*>> m;
            for (const auto& p : kQuestPages) m[Lower(p.name)].push_back(&p);
            return m;
        }();
        if (!english.empty()) {
            if (const auto it = by_name.find(Lower(english)); it != by_name.end()) {
                const auto same_id = std::ranges::find_if(it->second, [&](const auto* p) { return p->id == id; });
                return same_id != it->second.end() ? *same_id : it->second.front();
            }
        }
        const auto it = std::ranges::find_if(kQuestPages, [&](const auto& p) { return p.id == id; });
        return it != std::end(kQuestPages) ? &*it : nullptr;
    }

    static std::vector<std::string> MapFiles(const quest_wiki_data::QuestPage& page)
    {
        std::vector<std::string> out;
        std::string_view rest = page.maps;
        while (!rest.empty()) {
            const auto bar = rest.find('|');
            out.emplace_back(rest.substr(0, bar));
            rest = bar == std::string_view::npos ? std::string_view{} : rest.substr(bar + 1);
        }
        return out;
    }

    // A wiki picture scaled to fit `max` (aspect kept); a placeholder while it loads.
    static void DrawWikiPicture(const std::string& file, ImVec2 max)
    {
        const ImTextureID tex = wiki_images::Texture(file);
        const ImVec2 size = wiki_images::Size(file);
        if (!tex || size.x <= 0 || size.y <= 0) {
            ImGui::TextDisabled("%s", wiki_images::Failed(file) ? TR("The map could not be loaded.") : TR("Loading the map..."));
            return;
        }
        const float k = std::min({max.x / size.x, max.y / size.y, 1.0f});
        ImGui::Image(ImTextureRef(tex), ImVec2(size.x * k, size.y * k));
    }

    // The window with a quest's route maps from the wiki (several: one tab each).
    void DrawMapWindow()
    {
        if (!map_quest_) return;
        const auto files = MapFiles(*map_quest_);
        bool open = true;
        // The window fits the picture: drawn at its own size, at most 85% of the screen.
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        const ImVec2 max(std::max(200.0f, display.x * 0.85f), std::max(150.0f, display.y * 0.85f - 80.0f));
        if (ImGui::Begin(std::format("{}: {}###eqmap", TR("Quest map"), map_quest_->name).c_str(), &open,
                         ImGuiWindowFlags_AlwaysAutoResize)) {
            if (ui::WikiButton()) wiki_cache::Open(map_quest_->page);
            if (files.size() > 1 && ImGui::BeginTabBar("##maps")) {
                for (size_t i = 0; i < files.size(); ++i) {
                    if (ImGui::BeginTabItem(std::format("{} {}###m{}", TR("Map"), i + 1, i).c_str())) {
                        DrawWikiPicture(files[i], max);
                        ImGui::EndTabItem();
                    }
                }
                ImGui::EndTabBar();
            }
            else if (!files.empty()) {
                DrawWikiPicture(files.front(), max);
            }
        }
        ImGui::End();
        if (!open) map_quest_ = nullptr;
    }

    // A quest belongs to the campaign of the map it takes place on (else the map it was given on).
    // Zaishen quests, events and anything from the core or bonus areas are "general".
    static OverviewRow RowOf(const GW::Quest& q)
    {
        OverviewRow r;
        r.id = static_cast<uint32_t>(q.quest_id);
        if (q.name) r.name = game_text::Decode(q.name);
        if (r.name.empty()) r.name = TRF("Quest {}", r.id);
        r.wiki = WikiPageOf(r.id, q.name ? game_text::Decode(q.name, game_text::kEnglish) : std::string());
        r.primary = (q.log_state & 0x20) != 0;
        r.completed = (q.log_state & 0x2) != 0;
        const uint32_t to = static_cast<uint32_t>(q.map_to), from = static_cast<uint32_t>(q.map_from);
        r.map = to ? to : from;
        const auto* info = r.map ? GW::Map::GetMapInfo(static_cast<GW::Constants::MapID>(r.map)) : nullptr;
        if (!info && from) {
            r.map = from;
            info = GW::Map::GetMapInfo(static_cast<GW::Constants::MapID>(from));
        }
        const bool zaishen = r.name.find("Zaishen") != std::string::npos || IsZaishenQuestToday(r.name) ||
                             (q.location && game_text::Decode(q.location, game_text::kEnglish).find("Zaishen") != std::string::npos);
        if (zaishen) {
            r.tab = kTabZaishen;
            r.zaishen_type = ZaishenQuestType(r.name);
            if (r.name.find("Zaishen") == std::string::npos) r.name = TRF("Zaishen: {}", r.name);
            return r;
        }
        if (!info) return r;
        r.region = static_cast<uint32_t>(info->region);
        switch (info->campaign) {
        case GW::Constants::Campaign::Prophecies: r.tab = kTabProphecies; break;
        case GW::Constants::Campaign::Factions: r.tab = kTabFactions; break;
        case GW::Constants::Campaign::Nightfall: r.tab = kTabNightfall; break;
        case GW::Constants::Campaign::EyeOfTheNorth: r.tab = kTabEotn; break;
        default: break;
        }
        return r;
    }

    // One tab of the log: regions (Istan, Kourna, ...) with their maps and the quests on them.
    // The main quest is orange, every other quest green.
    void DrawQuestTab(const std::vector<const OverviewRow*>& rows, int tab, const std::unordered_map<uint32_t, size_t>& route_pos)
    {
        // Inside a mission of this campaign: the mission is the first entry; click it to see it on the right.
        if (in_mission_) {
            const auto* mi = GW::Map::GetMapInfo(static_cast<GW::Constants::MapID>(map_));
            int mission_tab = -1;
            if (mi) {
                switch (mi->campaign) {
                case GW::Constants::Campaign::Prophecies: mission_tab = kTabProphecies; break;
                case GW::Constants::Campaign::Factions: mission_tab = kTabFactions; break;
                case GW::Constants::Campaign::Nightfall: mission_tab = kTabNightfall; break;
                case GW::Constants::Campaign::EyeOfTheNorth: mission_tab = kTabEotn; break;
                default: break;
                }
            }
            if (mission_tab == tab) {
                if (ImGui::Selectable(std::format("{}###eqmission", TRF("Mission: {}", game_text::MapName(map_))).c_str(), show_mission_)) {
                    show_mission_ = true;
                }
                ImGui::Separator();
            }
        }
        if (rows.empty()) {
            ImGui::TextDisabled("%s", TR("No quests of this campaign in your quest log."));
            return;
        }
        const auto order = RegionOrder(tab);
        const auto rank = [&](uint32_t region) {
            const auto it = std::ranges::find(order, region);
            return it != order.end() ? static_cast<uint32_t>(it - order.begin()) : 1000 + region;
        };
        std::map<uint32_t, std::map<std::string, std::vector<const OverviewRow*>>> grouped;  // rank -> map name -> quests
        // Zaishen quests: by type (Vanquish, Mission, Bounty, Combat), not by region or map.
        static constexpr uint32_t kZaishenRank[] = {1, 0, 2, 3};  // by type index -> position
        const bool zaishen_tab = tab == kTabZaishen;
        for (const auto* r : rows) {
            if (zaishen_tab) {
                grouped[r->zaishen_type >= 0 ? kZaishenRank[r->zaishen_type] : 10][std::string()].push_back(r);
                continue;
            }
            const auto& map_name = game_text::MapName(r->map);
            grouped[rank(r->region)][map_name.empty() ? std::string("?") : map_name].push_back(r);
        }
        const auto active = static_cast<uint32_t>(GW::QuestMgr::GetActiveQuestId());
        constexpr ImVec4 kMain(1.0f, 0.55f, 0.1f, 1.0f);
        const ImVec4 kSide = ImGui::ColorConvertU32ToFloat4(ui::color::Success);
        const bool reset = tab >= 0 && tab < 32 && (collapse_pending_ & (1u << tab));
        if (reset) collapse_pending_ &= ~(1u << tab);
        const auto* here_info = GW::Map::GetMapInfo(GW::Map::GetMapID());
        const uint32_t here_region = here_info ? static_cast<uint32_t>(here_info->region) : 0xFFFFFFFFu;
        for (auto& [group_rank, maps] : grouped) {
            const uint32_t region = zaishen_tab ? group_rank : maps.begin()->second.front()->region;
            size_t count = 0;
            for (const auto& [m, quests] : maps) count += quests.size();
            if (reset) ImGui::SetNextItemOpen(region == here_region, ImGuiCond_Always);
            if (!ImGui::CollapsingHeader(TRF("{} ({})###eqregion{}_{}", zaishen_tab ? ZaishenTypeName(maps.begin()->second.front()->zaishen_type) : RegionName(region), count, tab, region).c_str())) continue;
            ImGui::PushID(static_cast<int>(region));
            constexpr ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp;
            if (ImGui::BeginTable("quests", 5, flags)) {
                ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed);
                ImGui::TableSetupColumn(TR("Quest"), ImGuiTableColumnFlags_WidthStretch, 4.0f);
                ImGui::TableSetupColumn(TR("Wiki"), ImGuiTableColumnFlags_WidthFixed);
                ImGui::TableSetupColumn(TR("Way"), ImGuiTableColumnFlags_WidthFixed);
                ImGui::TableSetupColumn(TR("Time"), ImGuiTableColumnFlags_WidthFixed);
                for (auto& [map_name, quests] : maps) {
                    if (!zaishen_tab) {
                        ImGui::TableNextRow();
                        ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, ui::color::AccentSoft);
                        ImGui::TableNextColumn();
                        ImGui::TableNextColumn();
                        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui::color::Accent), "%s", map_name.c_str());
                    }
                    std::ranges::stable_sort(quests, [](const OverviewRow* a, const OverviewRow* b) { return a->primary && !b->primary; });
                    for (const auto* r : quests) DrawQuestRow(*r, active, route_pos, r->primary ? kMain : kSide);
                }
                ImGui::EndTable();
            }
            ImGui::PopID();
        }
    }

    void DrawQuestRow(const OverviewRow& r, uint32_t active, const std::unordered_map<uint32_t, size_t>& route_pos, const ImVec4& color)
    {
        const auto pos = route_pos.find(r.id);
        const bool held = std::ranges::any_of(on_hold_, [&](const Stop& s) { return s.quest_id == r.id; });
        ImGui::PushID(static_cast<int>(r.id));
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        if (pos != route_pos.end()) ImGui::Text("%zu", pos->second + 1);
        ImGui::TableNextColumn();
        ImGui::PushStyleColor(ImGuiCol_Text, color);
        if (ImGui::Selectable(r.name.c_str(), r.id == active && !(in_mission_ && show_mission_), ImGuiSelectableFlags_AllowOverlap)) {
            Activate(r.id);
            show_mission_ = false;
        }
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s\n%s", r.primary ? TR("Main quest: click to make it the active quest") : TR("Make this the active quest"),
                              TR("Double-click (in an outpost): travel to the nearest outpost"));
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && travel_api::TravelToQuest(r.id, r.map)) close_window_ = true;
        }
        if (r.completed) {
            ImGui::SameLine();
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui::color::Accent), "%s", TR("reward"));
        }
        ImGui::TableNextColumn();
        if (r.wiki) {
            if (ui::WikiButton()) wiki_cache::Open(r.wiki->page);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Open %s on the Guild Wars Wiki"), r.wiki->page);
            if (r.wiki->maps[0]) {
                ImGui::SameLine();
                if (ImGui::SmallButton(TR("Map"))) map_quest_ = map_quest_ == r.wiki ? nullptr : r.wiki;
                if (ImGui::BeginItemTooltip()) {
                    DrawWikiPicture(MapFiles(*r.wiki).front(), ImVec2(320.0f, 320.0f));
                    ImGui::TextDisabled("%s", TR("Click: show the map in its own window"));
                    ImGui::EndTooltip();
                }
            }
        }
        ImGui::TableNextColumn();
        if (pos != route_pos.end()) {
            const auto& leg = legs_[pos->second];
            const Stop& s = stops_[order_[pos->second] - 1];
            if ((leg.kind == eq::LegKind::Travel || (leg.kind == eq::LegKind::Walk && s.outpost != map_)) && s.outpost) {
                if (ImGui::SmallButton(TR("Travel"))) travel_api::TravelToMap(s.map);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Travel to %s"), game_text::MapName(s.outpost).c_str());
            }
            else {
                ImGui::TextDisabled("%s", LegText(leg.kind));
            }
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(FormatTime(leg.seconds).c_str());
        }
        else if (held) {
            if (ImGui::SmallButton(TR("Plan it again"))) {
                std::erase_if(held_, [&](const Held& h) { return h.quest_id == r.id; });
                Replan();
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("On hold: the collector wants items you do not have yet"));
        }
        else {
            ImGui::TextDisabled("%s", TR("no waypoint"));
        }
        ImGui::PopID();
    }

    // The tab bar spans the whole window (DrawOverview); below it each tab shows two columns with a
    // draggable divider: the tab's content on the left, the mission and the active quest on the right.
    template <typename F, typename R = std::nullptr_t>
    void DrawSplit(F&& left_content, R right_content = nullptr)
    {
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        const float bar = 6.0f;
        const float gap = bar + spacing * 2.0f;
        const float total = std::max(100.0f, ImGui::GetContentRegionAvail().x - gap);
        const float minw = std::min(120.0f, total * 0.3f);
        const float h = std::max(50.0f, ImGui::GetContentRegionAvail().y - ImGui::GetTextLineHeightWithSpacing() * 2.5f);
        static float split_ratio = 0.5f;   // share of the width given to the left column
        const float left = std::clamp(std::floor(total * split_ratio), minw, total - minw);
        if (ImGui::BeginChild("##eqleft", ImVec2(left, h))) left_content();
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::InvisibleButton("##eqsplit", ImVec2(bar, h));
        if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        if (ImGui::IsItemActive()) {
            split_ratio = std::clamp((left + ImGui::GetIO().MouseDelta.x) / total, minw / total, 1.0f - minw / total);
        }
        {
            const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
            const float cx = std::floor((a.x + b.x) * 0.5f);
            ImGui::GetWindowDrawList()->AddLine(ImVec2(cx, a.y), ImVec2(cx, b.y),
                ImGui::GetColorU32(ImGui::IsItemActive() ? ImGuiCol_SeparatorActive : ImGui::IsItemHovered() ? ImGuiCol_SeparatorHovered : ImGuiCol_Separator), 2.0f);
        }
        ImGui::SameLine();
        if (ImGui::BeginChild("##eqright", ImVec2(0, h), ImGuiChildFlags_Borders)) {
            if constexpr (!std::is_null_pointer_v<R>) {
                right_content();
            }
            else {
                if (in_mission_ && show_mission_) DrawMissionWindow();
                else DrawQuestDetails();
            }
        }
        ImGui::EndChild();
    }

    void DrawWindow()
    {
        // Freshly opened (not drawn last frame): every region section collapses again except the current one.
        const int frame = ImGui::GetFrameCount();
        if (frame != last_draw_frame_ + 1) {
            collapse_pending_ = ~0u;
            select_here_tab_ = true;
        }
        last_draw_frame_ = frame;
        DrawOverview();
    }
    int last_draw_frame_ = -10;
    bool select_here_tab_ = false;  // freshly opened: jump to the tab of the campaign we are in
    uint32_t collapse_pending_ = 0;  // bit per tab: its regions still need the open/closed reset

    // Quest log text as the game shows it: line breaks kept, colour and other tags dropped.
    static std::string QuestText(const wchar_t* enc)
    {
        if (!enc || !*enc) return {};
        const std::string& markup = game_text::DecodeMarkup(enc);
        std::string out;
        for (size_t i = 0; i < markup.size();) {
            if (markup[i] != '<') {
                out.push_back(markup[i++]);
                continue;
            }
            const size_t end = markup.find('>', i);
            if (end == std::string::npos) break;
            const std::string tag = Lower(std::string_view(markup).substr(i + 1, end - i - 1));
            if (tag.starts_with("br") || tag == "p" || tag == "/p") out.push_back('\n');
            i = end + 1;
        }
        const size_t first = out.find_first_not_of(" \n\r\t");
        if (first == std::string::npos) return {};
        return out.substr(first, out.find_last_not_of(" \n\r\t") - first + 1);
    }

    // A quest's objectives are separated by 0x2; each is "<flag> 0x10A <text> 0x1", the flag 0x2AF5 when done.
    // One bullet per objective, a finished one muted and struck through, like the old quest log.
    static bool DrawQuestObjectives(const wchar_t* enc)
    {
        if (!enc || !*enc) return false;
        struct Item {
            std::string text;
            bool done;
        };
        std::vector<Item> items;
        for (std::wstring_view rest(enc); !rest.empty();) {
            const size_t cut = rest.find(L'\x2');
            const std::wstring_view part = rest.substr(0, cut);
            rest = cut == std::wstring_view::npos ? std::wstring_view() : rest.substr(cut + 1);
            const size_t start = part.find(L'\x10A');
            if (start == std::wstring_view::npos) return false;
            std::wstring body(part.substr(start + 1));
            if (!body.empty() && body.back() == L'\x1') body.pop_back();
            std::string text = game_text::Decode(body);
            if (text.empty() || text == " ") return false;
            items.push_back({std::move(text), part.front() == 0x2AF5});
        }
        if (items.empty()) return false;
        const ImVec4 muted = ImGui::ColorConvertU32ToFloat4(ui::color::TextMuted);
        for (const auto& item : items) {
            const float wrap = std::max(40.0f, ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize("- ").x);
            std::vector<std::string> lines;
            std::string line;
            for (size_t pos = 0; pos <= item.text.size();) {
                size_t next = item.text.find_first_of(" \n", pos);
                if (next == std::string::npos) next = item.text.size();
                const std::string word = item.text.substr(pos, next - pos);
                const bool newline = next < item.text.size() && item.text[next] == '\n';
                const std::string joined = line.empty() ? word : line + " " + word;
                if (!line.empty() && ImGui::CalcTextSize(joined.c_str()).x > wrap) {
                    lines.push_back(std::move(line));
                    line = word;
                }
                else {
                    line = joined;
                }
                if (newline) {
                    lines.push_back(std::move(line));
                    line.clear();
                }
                pos = next + 1;
            }
            if (!line.empty()) lines.push_back(std::move(line));
            for (size_t i = 0; i < lines.size(); ++i) {
                if (item.done) ImGui::PushStyleColor(ImGuiCol_Text, muted);
                ImGui::TextUnformatted(i == 0 ? "-" : " ");
                ImGui::SameLine(0.0f, ImGui::CalcTextSize(" ").x);
                ImGui::TextUnformatted(lines[i].c_str());
                if (item.done) {
                    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
                    const float y = std::floor((a.y + b.y) * 0.5f);
                    ImGui::GetWindowDrawList()->AddLine(ImVec2(a.x, y), ImVec2(b.x, y), ImGui::GetColorU32(muted), 1.0f);
                    ImGui::PopStyleColor();
                }
            }
        }
        return true;
    }

    // The right column: everything the quest log knows about the active quest, then its wiki maps.
    void DrawQuestDetails()
    {
        GW::Quest* q = GW::QuestMgr::GetActiveQuest();
        if (!q) {
            ImGui::TextDisabled("%s", TR("No active quest: click a quest on the left to see it here."));
            return;
        }
        const OverviewRow r = RowOf(*q);
        // The game sends a quest's texts when asked; ask once per quest that has none yet.
        if ((!q->objectives || !q->description) && info_requested_ != r.id && sdk::GameplayAllowed()) {
            info_requested_ = r.id;
            const uint32_t id = r.id;
            GW::GameThread::Enqueue([id] { GW::QuestMgr::RequestQuestInfoId(static_cast<GW::Constants::QuestID>(id), false); });
        }
        constexpr ImVec4 kMain(1.0f, 0.55f, 0.1f, 1.0f);
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(r.primary ? kMain : ImGui::ColorConvertU32ToFloat4(ui::color::Success), "%s", r.name.c_str());
        if (r.completed) {
            ImGui::SameLine();
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui::color::Accent), "%s", TR("reward"));
        }
        if (const std::string category = QuestText(q->location); !category.empty()) ImGui::TextDisabled("%s", category.c_str());
        if (const std::string npc = QuestText(q->npc); !npc.empty()) ImGui::Text("%s: %s", TR("Given by"), npc.c_str());
        const auto from = static_cast<uint32_t>(q->map_from), to = static_cast<uint32_t>(q->map_to);
        if (from) ImGui::Text("%s: %s", TR("From map"), game_text::MapName(from).c_str());
        if (to && to != from) ImGui::Text("%s: %s", TR("To map"), game_text::MapName(to).c_str());

        const std::string description = QuestText(q->description);
        ImGui::SeparatorText(TR("Objectives"));
        if (!DrawQuestObjectives(q->objectives)) {
            const std::string objectives = QuestText(q->objectives);
            if (objectives.empty()) ImGui::TextDisabled("%s", TR("Loading the quest text..."));
            else ImGui::TextUnformatted(objectives.c_str());
        }
        if (!description.empty()) {
            ImGui::SeparatorText(TR("Description"));
            ImGui::TextUnformatted(description.c_str());
        }
        ImGui::PopTextWrapPos();

        if (!r.wiki) return;
        ImGui::SeparatorText(TR("Wiki"));
        if (ui::WikiButton()) wiki_cache::Open(r.wiki->page);
        if (!r.wiki->maps[0]) return;
        for (const auto& file : MapFiles(*r.wiki)) {
            DrawWikiPicture(file, ImVec2(ImGui::GetContentRegionAvail().x, 10000.0f));
            if (ImGui::IsItemClicked()) map_quest_ = r.wiki;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Click: show the map in its own window"));
        }
    }

    void DrawOverview()
    {
        if (marker_mode_) {
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui::color::Accent), TR("Your world map markers: %zu stops, nearest first, ~%s"),
                               order_.size(), FormatTime(total_).c_str());
        }
        else if (order_.empty()) {
            ImGui::TextWrapped(unmarked_.empty() ? TR("No quests in your quest log.") : TR("None of your quests has a waypoint yet."));
        }
        else {
            ImGui::Text(TR("%zu stops, ~%s in all"), order_.size(), FormatTime(total_).c_str());
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(TR("Plan again"))) Replan();
        if (marker_mode_ && !order_.empty()) DrawRoute(ImGui::GetTextLineHeightWithSpacing() * 8.0f);

        std::vector<OverviewRow> rows;
        if (const auto* log = GW::QuestMgr::GetQuestLog()) {
            for (GW::Quest q : *log) rows.push_back(RowOf(q));
        }
        std::unordered_map<uint32_t, size_t> route_pos;
        if (!marker_mode_) {
            for (size_t k = 0; k < order_.size() && k < legs_.size(); ++k) {
                if (const Stop& s = stops_[order_[k] - 1]; s.kind == StopKind::Quest) route_pos.emplace(s.quest_id, k);
            }
        }
        if (ImGui::BeginTabBar("##eqtabs", ImGuiTabBarFlags_FittingPolicyScroll)) {
            // A character in pre-Searing only has that one category, with the dailies below it.
            const auto* here = GW::Map::GetMapInfo(GW::Map::GetMapID());
            const bool pre = here && here->region == GW::Region_Presearing;
            if (pre) {
                std::vector<const OverviewRow*> mine;
                for (const auto& r : rows) {
                    if (r.region == GW::Region_Presearing) mine.push_back(&r);
                }
                if (ImGui::BeginTabItem(std::format("{} ({})###eqtab_pre", TR("Pre-Searing"), mine.size()).c_str())) {
                    DrawSplit([&] {
                        // Two categories: the region with its maps, then the dailies (Vanguard quests).
                        DrawQuestTab(mine, kTabProphecies, route_pos);
                        if (ImGui::CollapsingHeader("Dailies###eqpredailies", ImGuiTreeNodeFlags_DefaultOpen)) dailies_.DrawPreSearing(settings_.daily);
                    });
                    ImGui::EndTabItem();
                }
            }
            int here_tab = -1;
            if (select_here_tab_ && !pre && here) {
                switch (here->campaign) {
                case GW::Constants::Campaign::Prophecies: here_tab = kTabProphecies; break;
                case GW::Constants::Campaign::Factions: here_tab = kTabFactions; break;
                case GW::Constants::Campaign::Nightfall: here_tab = kTabNightfall; break;
                case GW::Constants::Campaign::EyeOfTheNorth: here_tab = kTabEotn; break;
                default: break;
                }
            }
            select_here_tab_ = false;
            for (int tab = 0; tab < kQuestTabs && !pre; ++tab) {
                std::vector<const OverviewRow*> mine;
                for (const auto& r : rows) {
                    if (r.tab == tab) mine.push_back(&r);
                }
                if (ImGui::BeginTabItem(std::format("{} ({})###eqtab{}", TabName(tab), mine.size(), tab).c_str(), nullptr,
                                        tab == here_tab ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None)) {
                    DrawSplit([&] { DrawQuestTab(mine, tab, route_pos); });
                    ImGui::EndTabItem();
                }
            }
            if (!pre && ImGui::BeginTabItem(std::format("{}###eqtab_dailies", TR("Dailies")).c_str())) {
                DrawSplit([&] {
                    if (ImGui::CollapsingHeader(std::format("{}###eqdailyopt", TR("Options")).c_str())) {
                        if (dailies_.DrawOptions(settings_.daily)) RequestSave();
                    }
                    dailies_.DrawTable(settings_.daily);
                }, [&] { dailies_.DrawWikiPane(); });
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(std::format("{}###eqtab_history", TR("History")).c_str())) {
                DrawSplit([&] { if (history_.DrawTab(settings_.history_filter)) RequestSave(); }, [&] { history_.DrawDetails(); });
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        ImGui::Spacing();
        if (marker_mode_) {
            ImGui::TextDisabled(TR("Only reputation bounties and blessings join; quests return when every marker is reached."));
            ImGui::TextDisabled(TR("Shift+click on the world map sets and removes markers."));
        }
        else {
            ImGui::TextDisabled(GW::Map::GetInstanceType() == GW::Constants::InstanceType::Outpost
                                    ? TR("In town: every quest giver first. Planned again on every quest update and map change.")
                                    : TR("Planned again on every quest update and map change."));
        }
    }

    void DrawRoute(float height)
    {
        const auto active = static_cast<uint32_t>(GW::QuestMgr::GetActiveQuestId());
        constexpr ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp |
                                          ImGuiTableFlags_ScrollY;
        if (!ImGui::BeginTable("route", 5, flags, ImVec2(0, height))) return;
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn(marker_mode_ ? TR("Stop") : TR("Quest"), ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn(TR("Where"), ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn(TR("Way"), ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn(TR("Time"), ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();
        for (size_t k = 0; k < order_.size(); ++k) {
            const Stop& s = stops_[order_[k] - 1];
            const auto& leg = legs_[k];
            const bool giver = s.kind == StopKind::Giver || s.kind == StopKind::Buff;  // someone to talk to
            const bool mark = s.kind == StopKind::Marker;
            ImGui::PushID(static_cast<int>(k));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Text("%zu", k + 1);
            ImGui::TableNextColumn();
            if (giver) {
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(s.kind == StopKind::Buff ? ui::color::Success : ui::color::Accent),
                                   s.kind == StopKind::Buff ? "+" : "!");
                ImGui::SameLine();
            }
            else if (mark) {
                ImGui::TextColored(ImVec4(1.0f, 0.43f, 0.75f, 1.0f), "*");
                ImGui::SameLine();
            }
            if (ImGui::Selectable(StopName(s).c_str(), !giver && !mark && s.quest_id == active, ImGuiSelectableFlags_AllowOverlap)) {
                if (giver && !(s.agent_id & kFarGiver)) Target(s.agent_id);
                else if (!giver && !mark) {
                    Activate(s.quest_id);
                    show_mission_ = false;
                }
            }
            if (ImGui::IsItemHovered()) {
                if (mark) ImGui::SetTooltip(TR("Your world map marker%s%s"), s.boss.empty() ? "" : TR("\nBoss: "), s.boss.c_str());
                else if (giver) ImGui::SetTooltip("%s", s.kind == StopKind::Buff ? TR("Bounty or blessing: click to target") : TR("Quest giver: click to target"));
                else {
                    ImGui::SetTooltip("%s\n%s", TR("Make this the active quest"), TR("Double-click (in an outpost): travel to the nearest outpost"));
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && travel_api::TravelToQuest(s.quest_id, s.map)) close_window_ = true;
                }
            }
            if (s.completed) {
                ImGui::SameLine();
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui::color::Success), "reward");
            }
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(game_text::MapName(s.map).c_str());
            ImGui::TableNextColumn();
            if ((leg.kind == eq::LegKind::Travel || (leg.kind == eq::LegKind::Walk && s.outpost != map_)) && s.outpost) {
                if (ImGui::SmallButton(TR("Travel"))) travel_api::TravelToMap(s.map);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Travel to %s"), game_text::MapName(s.outpost).c_str());
            }
            else {
                ImGui::TextDisabled("%s", s.kind == StopKind::Buff ? "bounty" : giver ? "talk" : LegText(leg.kind));
            }
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(FormatTime(leg.seconds).c_str());
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    void DrawMissionWindow()
    {
        ImGui::Text(TR("Mission: %s"), game_text::MapName(map_).c_str());
        const auto* guide = Guide();
        if (guide) {
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(guide->bonus_done ? ui::color::Success : ui::color::Warning), "%s",
                               guide->bonus_done ? TR("Guided by a recorded run with the bonus.") : TR("Guided by a recorded run without the bonus."));
        }
        else {
            ImGui::TextWrapped(TR("No recorded run yet: this run is recorded, the next one guides you from objective to objective."));
        }
        ImGui::TextDisabled(TR("Recording: %zu trail points, %zu objectives done."), run_.trail.size(), run_.points.size());
        const auto heading = goal_key_;
        if (heading && heading->kind != GoalKind::Recorded) {
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui::color::Accent), "> %s", heading->kind == GoalKind::Marker ? TR("Heading to the mission marker")
                                                                                      : heading->kind == GoalKind::Npc ? TR("Heading to someone with a task")
                                                                                                                       : TR("Heading to the nearest foe"));
        }
        if (ImGui::BeginTable("objectives", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn(TR("Objective"), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn(TR("Kind"), ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn(TR("Waypoint"), ImGuiTableColumnFlags_WidthFixed);
            for (const auto& o : objectives_) {
                if (!o.bullet) continue;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                const bool is_next = heading && heading->kind == GoalKind::Recorded && heading->id == o.id;
                const ImU32 col = o.completed ? ui::color::TextMuted : is_next ? ui::color::Accent : ui::color::Text;
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(col), "%s %s", o.completed ? "done" : is_next ? ">" : "-",
                                   ObjectiveText(o.id).c_str());
                ImGui::TableNextColumn();
                if (o.bonus) ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui::color::Accent), TR("Bonus"));
                ImGui::TableNextColumn();
                const bool recorded = guide && std::ranges::any_of(guide->points, [&](const GuidePoint& p) { return p.objective_id == o.id; });
                ImGui::TextDisabled("%s", recorded ? "recorded" : "-");
            }
            ImGui::EndTable();
        }
        if (guide) {
            if (ImGui::SmallButton(TR("Forget this mission's route"))) {
                std::erase_if(settings_.missions, [this](const MissionGuide& g) { return g.map_id == map_; });
                RequestSave();
            }
        }
        DrawWalkthrough();
    }

    // The "Walkthrough" section of the mission's wiki page (English), with its sub-sections
    // such as "Bonus" and "Hard mode".
    void DrawWalkthrough()
    {
        const std::string& page = game_text::MapName(map_, game_text::kEnglish);
        if (!ImGui::CollapsingHeader(TR("Walkthrough (Guild Wars Wiki)"), ImGuiTreeNodeFlags_DefaultOpen)) return;
        if (page.empty()) {
            ImGui::TextDisabled("%s", TR("Loading the walkthrough from the wiki..."));
            return;
        }
        const auto& lookup = wiki_.Get(page);
        if (lookup.state == wiki_cache::State::Loading) {
            ImGui::TextDisabled("%s", TR("Loading the walkthrough from the wiki..."));
            return;
        }
        if (lookup.state == wiki_cache::State::Failed || lookup.page.walkthrough.empty()) {
            ImGui::TextDisabled("%s", lookup.state == wiki_cache::State::Failed ? TR("The walkthrough could not be loaded.")
                                                                               : TR("The wiki page has no walkthrough."));
            if (ui::WikiButton()) wiki_cache::Open(page);
            return;
        }
        const float indent = ImGui::GetStyle().IndentSpacing;
        ImGui::PushTextWrapPos(0.0f);
        for (const auto& b : lookup.page.walkthrough) {
            using Kind = wiki::TextBlock::Kind;
            if (b.kind == Kind::Heading) {
                const bool bonus = b.text.find("Bonus") != std::string::npos;
                if (b.level <= 3) ImGui::Spacing();
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(bonus ? ui::color::Success : b.level <= 3 ? ui::color::Accent : ui::color::TextSecondary),
                                   "%s", b.text.c_str());
                continue;
            }
            const float x = indent * static_cast<float>(b.level + (b.kind == Kind::Bullet ? 1 : 0));
            if (x > 0) ImGui::Indent(x);
            if (b.kind == Kind::Bullet) {
                ImGui::Bullet();
                ImGui::SameLine();
            }
            ImGui::TextUnformatted(b.text.c_str());
            if (x > 0) ImGui::Unindent(x);
        }
        ImGui::PopTextWrapPos();
        if (ui::WikiButton()) wiki_cache::Open(page);
    }

    // Plan
    uint64_t plan_ = 0;
    std::vector<Stop> stops_;      // quests in log order, then quest givers
    std::vector<Stop> unmarked_;
    std::vector<Stop> on_hold_;    // quests left out: a collector wants items you lack
    struct Held {
        uint32_t quest_id = 0;
        pathing::Vec2 marker;  // the step it was held at
    };
    std::vector<Held> held_;
    std::vector<size_t> order_;    // 1-based indices into stops_; givers not worth a detour are left out
    std::vector<eq::Leg> legs_;    // the leg to each stop of order_
    float total_ = 0;
    std::optional<StopKey> heading_;
    eq::Place start_;
    pathing::Vec2 start_pos_;
    uint32_t start_layer_ = 0;
    bool start_ok_ = false;

    // Walkable path lengths (gwinches), (n + 1)^2, -1 where unknown
    std::vector<std::vector<float>> paths_;
    bool measured_ = false;
    uint64_t tried_paths_ = 0;
    std::future<PathResult> job_;

    // Missions
    bool in_mission_ = false;
    bool show_mission_ = true;  // right column: the mission (true) or the active quest (false)
    std::vector<ObjectiveView> objectives_;
    Run run_;
    size_t progress_ = 0;  // trail point of the recorded run you are at
    std::optional<GoalKey> goal_key_;  // the goal you are heading to
    std::future<pathing::Path> goal_job_;
    SteadyClock::time_point goal_job_at_{};
    pathing::Vec2 goal_job_for_;
    uint32_t goal_job_map_ = 0;
    std::vector<pathing::Vec2> goal_path_;  // walkable path to goal_path_for_, from where you were
    pathing::Vec2 goal_path_for_;

    // Triggers
    uint32_t map_ = 0;
    bool loading_seen_ = true;
    uint64_t signature_ = 0;
    bool dirty_ = true;
    SteadyClock::time_point dirty_at_{};
    std::deque<uint32_t> requests_;
    SteadyClock::time_point last_request_{};
    std::unordered_map<uint32_t, Outpost> outposts_;
    std::vector<uint32_t> talked_;  // quest givers and buff givers you have been at on this map
    std::vector<world_markers::Marker> open_markers_;
    bool marker_mode_ = false;      // your markers are the route
    QuestHistory history_;
    DailyPanel dailies_;
    const quest_wiki_data::QuestPage* map_quest_ = nullptr;  // the quest whose wiki map window is open
    bool close_window_ = false;  // a double click set off to a quest: close the window after this frame
    uint32_t info_requested_ = 0;  // the quest whose log texts were asked for last
    wiki_cache::Cache wiki_;       // mission pages, for their walkthrough
    GW::HookEntry dialog_entry_;
    uint32_t dialog_agent_ = 0;  // whom the open dialog is with
};

}

sdk::IModule* CreateEasyQuest()
{
    return new EasyQuest();
}

}
