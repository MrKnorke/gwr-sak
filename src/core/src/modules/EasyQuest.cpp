#include "BuiltinModules.h"
#include "EasyQuestLogic.h"
#include "TravelApi.h"
#include "WorldMarkersApi.h"

#include "GameText.h"
#include "MapGeometry.h"
#include "QuestRoute.h"

#include <gwr/sdk/ModuleBase.h>
#include <gwr/sdk/Widget.h>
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
#include <chrono>
#include <cmath>
#include <deque>
#include <format>
#include <future>
#include <limits>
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
        world_markers::SetNext(0);
        if (job_.valid()) job_.wait();
        if (goal_job_.valid()) goal_job_.wait();
    }

    void __cdecl Draw(bool* visible) override
    {
        Tick();
        if (settings_.show_navi) DrawNavi();
        if (!*visible) return;
        ImGui::SetNextWindowSize(ImVec2(480, 340), ImGuiCond_FirstUseEver);
        if (ImGui::Begin(TR("easyQuest##gwr"), visible)) {
            if (in_mission_) DrawMissionWindow();
            else DrawWindow();
        }
        ImGui::End();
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

    void CollectQuests()
    {
        if (const auto* log = GW::QuestMgr::GetQuestLog()) {
            for (const auto& q : *log) {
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
            if (const auto& n = game_text::Decode(s.name); !n.empty()) return n;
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

    void DrawWindow()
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
        if (!order_.empty()) DrawRoute();
        if (!on_hold_.empty()) {
            ImGui::TextDisabled(TR("On hold: the collector wants items you do not have yet"));
            for (const auto& s : on_hold_) {
                ImGui::PushID(static_cast<int>(s.quest_id));
                ImGui::BulletText("%s", StopName(s).c_str());
                ImGui::SameLine();
                if (ImGui::SmallButton(TR("Plan it again"))) {
                    std::erase_if(held_, [&](const Held& h) { return h.quest_id == s.quest_id; });
                    Replan();
                }
                ImGui::PopID();
            }
        }
        if (!unmarked_.empty() && ImGui::CollapsingHeader(TRF("Without a waypoint ({})###unmarked", unmarked_.size()).c_str())) {
            for (const auto& s : unmarked_) {
                ImGui::BulletText("%s", StopName(s).c_str());
                if (s.map) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("%s", game_text::MapName(s.map).c_str());
                }
            }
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

    void DrawRoute()
    {
        const auto active = static_cast<uint32_t>(GW::QuestMgr::GetActiveQuestId());
        constexpr ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp |
                                          ImGuiTableFlags_ScrollY;
        if (!ImGui::BeginTable("route", 5, flags, ImVec2(0, -ImGui::GetTextLineHeightWithSpacing() * 2.5f))) return;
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
                else if (!giver && !mark) Activate(s.quest_id);
            }
            if (ImGui::IsItemHovered()) {
                if (mark) ImGui::SetTooltip(TR("Your world map marker%s%s"), s.boss.empty() ? "" : TR("\nBoss: "), s.boss.c_str());
                else ImGui::SetTooltip(s.kind == StopKind::Buff ? TR("Bounty or blessing: click to target")
                                       : giver                  ? TR("Quest giver: click to target")
                                                                : TR("Make this the active quest"));
            }
            if (s.completed) {
                ImGui::SameLine();
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui::color::Success), "reward");
            }
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(game_text::MapName(s.map).c_str());
            ImGui::TableNextColumn();
            if (leg.kind == eq::LegKind::Travel && s.outpost) {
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
    GW::HookEntry dialog_entry_;
    uint32_t dialog_agent_ = 0;  // whom the open dialog is with
};

}

sdk::IModule* CreateEasyQuest()
{
    return new EasyQuest();
}

}
