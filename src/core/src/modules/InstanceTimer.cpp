#include "BuiltinModules.h"

#include "../game/GameText.h"

#include <gwr/I18n.h>
#include <gwr/Json.h>
#include <gwr/Paths.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/sdk/Widget.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/AgentIDs.h>
#include <GWCA/Constants/Constants.h>
#include <GWCA/Constants/Maps.h>
#include <GWCA/Constants/Skills.h>
#include <GWCA/Context/CharContext.h>
#include <GWCA/Context/GameContext.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameContainers/GamePos.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Map.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/ChatMgr.h>
#include <GWCA/Managers/EffectMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/StoCMgr.h>
#include <GWCA/Managers/UIMgr.h>
#include <GWCA/Packets/Opcodes.h>
#include <GWCA/Packets/StoC.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <format>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace gwr::core {

inline namespace instancetimer_impl {

using GW::Constants::MapID;
using GW::Constants::SkillID;

struct ExtraTimer {
    std::string text;
    ImU32 color = IM_COL32(255, 255, 255, 255);
};

struct SpiritEffect {
    SkillID skill;
    const char* name;
};

constexpr std::array kSpiritEffects{
    SpiritEffect{SkillID::Edge_of_Extinction, "EoE"},
    SpiritEffect{SkillID::Quickening_Zephyr, "QZ"},
    SpiritEffect{SkillID::Famine, "Famine"},
    SpiritEffect{SkillID::Symbiosis, "Symbiosis"},
    SpiritEffect{SkillID::Winnowing, "Winnowing"},
    SpiritEffect{SkillID::Union, "Union"},
    SpiritEffect{SkillID::Shelter, "Shelter"},
    SpiritEffect{SkillID::Displacement, "Displacement"},
    SpiritEffect{SkillID::Life, "Life"},
    SpiritEffect{SkillID::Recuperation, "Recuperation"},
    SpiritEffect{SkillID::Winds, "Winds"},
    SpiritEffect{SkillID::Frozen_Soil, "Frozen Soil"},
};

// Seconds between the DoA cave (Foundry/Veil) waves after the trigger dialogue.
constexpr std::array<uint32_t, 12> kCaveSpawnIntervals{12, 12, 12, 12, 12, 12, 10, 10, 10, 10, 10, 10};

constexpr ImU32 kGreen = IM_COL32(0, 255, 0, 255);
constexpr ImU32 kRed = IM_COL32(255, 0, 0, 255);
constexpr ImU32 kWhite = IM_COL32(255, 255, 255, 255);

bool InExplorable(MapID map)
{
    return GW::Map::GetMapID() == map && GW::Map::GetInstanceType() == GW::Constants::InstanceType::Explorable;
}

constexpr uint32_t kUnknown = std::numeric_limits<uint32_t>::max();
constexpr uint32_t kDoaMapFile = 219215;
constexpr size_t kMaxRunsInMemory = 200;
constexpr uint32_t kNonCombatBits = 0x6E6F6E63;

enum DoaZone : uint32_t { Foundry = 0x273F, Veil, Gloom, City };

enum DoorId : uint32_t {
    DeepRoom1A = 12669, DeepRoom1B = 11692, DeepRoom2A = 54552, DeepRoom2B = 1760,
    DeepRoom3A = 45425, DeepRoom3B = 48290, DeepRoom4A = 40330, DeepRoom4B = 60114,
    DeepRoom5 = 29594, DeepRoom6 = 49742, DeepRoom7 = 55680, DeepRoom11 = 28961,
    DoaFoundryEntrance = 39534, DoaFoundryR1R2 = 6356, DoaFoundryR2R3 = 45276, DoaFoundryR3R4 = 55421,
    DoaFoundryR4R5 = 49719, DoaFoundryR5Bb = 45667, DoaCityEntrance = 63939, DoaCityWall = 54727,
    DoaVeil360Left = 13005, DoaVeil360Middle = 11772, DoaVeil360Right = 28851, DoaVeilDerv = 56510,
    DoaVeilRanger = 4753, DoaVeilNecro = 46650, DoaVeilMes = 29594, DoaVeilEle = 49742,
    DoaVeilMonk = 55680, DoaVeilGloom = 28961,
};

enum class EventType {
    ServerMessage, DisplayDialogue, InstanceLoadInfo, InstanceEnd, DoorOpen, DoorClose, ObjectiveStarted,
    ObjectiveDone, AgentUpdateAllegiance, DoaCompleteZone, CountdownStart, DungeonReward
};

enum class Status : uint32_t { NotStarted, Started, Completed, Failed };

struct ObjectiveEvent {
    EventType type{};
    uint32_t id1 = 0;
    uint32_t id2 = 0;
    std::wstring message;
};

struct InstanceTimerSettings {
    // Run timer widget.
    bool milliseconds = false;
    bool hide_in_outposts = false;
    float size = 30.0f;
    bool show_current_objective = true;
    // Area timers from GWToolbox's timer widget.
    float extra_size = 18.0f;
    bool show_deep_timer = true;
    bool show_urgoz_timer = true;
    bool show_doa_timer = true;
    bool show_dungeon_traps_timer = true;
    bool show_spirit_timers = true;
    std::vector<uint32_t> spirit_timers = {static_cast<uint32_t>(SkillID::Edge_of_Extinction),
                                           static_cast<uint32_t>(SkillID::Quickening_Zephyr)};
    // Objective splits.
    bool show_splits_window = false;
    bool show_decimal = false;
    bool show_start_column = true;
    bool show_end_column = true;
    bool show_time_column = true;
    bool show_current_run_window = false;
    bool auto_send_age = false;
    bool save_to_disk = true;
    bool show_past_runs = false;
    bool show_start_date_time = false;
    bool show_detailed_objectives = true;
};

struct SavedObjective {
    std::string name;
    uint32_t status = 0;
    uint32_t start = kUnknown;
    uint32_t done = kUnknown;
    std::optional<uint32_t> indent;
    std::optional<uint32_t> duration;
};

struct SavedRun {
    std::string name;
    uint32_t instance_start = 0;
    uint32_t utc_start = 0;
    std::vector<SavedObjective> objectives;
    std::optional<uint32_t> duration;
};

uint32_t NowMs()
{
    return static_cast<uint32_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

std::string FormatTime(uint32_t ms, bool decimal)
{
    if (ms == kUnknown) return "--:--";
    const uint32_t sec = ms / 1000;
    if (decimal) return std::format("{:02}:{:02}.{}", sec / 60, sec % 60, ms / 100 % 10);
    return std::format("{:02}:{:02}", sec / 60, sec % 60);
}

bool MessageMatches(const wchar_t* got, uint32_t got_len, const std::wstring& want, uint32_t want_len)
{
    if (!got || want.empty()) return false;
    for (uint32_t i = 0; i < got_len && i < want_len && i < want.size(); ++i) {
        if (want[i] != 0 && got[i] != want[i]) return false;
    }
    return true;
}

struct Objective {
    std::string name;
    int indent = 0;
    int completes_previous = 0;
    std::vector<ObjectiveEvent> start_events;
    std::vector<ObjectiveEvent> end_events;
    std::vector<Objective*> children;
    uint32_t start = kUnknown;
    uint32_t done = kUnknown;
    uint32_t duration = kUnknown;
    uint32_t start_point = 0;
    Status status = Status::NotStarted;
    std::wstring encoded_name;  // dynamic mission objective whose name is still being decoded
    uint32_t quest_id = 0;

    explicit Objective(std::string n) : name(std::move(n)) {}

    Objective* OnStart(EventType type, uint32_t id1 = 0, uint32_t id2 = 0)
    {
        start_events.push_back({type, id1, id2, {}});
        return this;
    }
    Objective* OnStartMsg(EventType type, uint32_t len, std::wstring msg)
    {
        start_events.push_back({type, len, 0, std::move(msg)});
        return this;
    }
    Objective* OnEnd(EventType type, uint32_t id1 = 0, uint32_t id2 = 0)
    {
        end_events.push_back({type, id1, id2, {}});
        return this;
    }
    Objective* OnEndMsg(EventType type, uint32_t len, std::wstring msg)
    {
        end_events.push_back({type, len, 0, std::move(msg)});
        return this;
    }

    // Names of mission objectives arrive encoded; swap in the decoded text once the game delivers it.
    void ResolveName()
    {
        if (encoded_name.empty()) return;
        const auto& decoded = game_text::Decode(encoded_name);
        if (decoded.empty()) return;
        name = decoded;
        encoded_name.clear();
    }

    bool IsDone() const { return done != kUnknown; }
    bool IsStarted() const { return IsDone() || start != kUnknown; }

    uint32_t Duration() const
    {
        if (status == Status::Started) return NowMs() - start_point;
        if (status == Status::Completed && start != kUnknown) return done - start;
        return duration;
    }
};

class ObjectiveSet {
public:
    uint32_t system_time = static_cast<uint32_t>(std::time(nullptr));
    uint32_t run_start = 0;
    uint32_t duration = kUnknown;
    std::wstring character_name;
    std::string name;
    uint32_t name_map = 0;
    bool active = true;
    bool failed = false;
    bool from_disk = false;
    bool collapse_once = false;
    bool generic = false;   // any map without a dedicated route: first objective is the whole run
    bool defeated = false;
    unsigned ui_id = 0;
    std::vector<std::unique_ptr<Objective>> objectives;

    const std::string& Name()
    {
        if (name.empty() && name_map) name = game_text::MapName(name_map);
        return name;
    }

    Objective* Add(std::string n, int completes_previous = 0)
    {
        auto obj = std::make_unique<Objective>(std::move(n));
        obj->completes_previous = completes_previous;
        objectives.push_back(std::move(obj));
        return objectives.back().get();
    }
    Objective* AddAfter(std::string n) { return Add(std::move(n), 1); }
    Objective* AddAfterAll(std::string n) { return Add(std::move(n), -1); }
    void AddQuest(std::string n, uint32_t id)
    {
        Add(std::move(n))->OnStart(EventType::ObjectiveStarted, id)->OnEnd(EventType::ObjectiveDone, id);
    }
    Objective* AddChild(Objective* parent, Objective* child)
    {
        parent->children.push_back(child);
        child->indent = parent->indent + 1;
        return child;
    }

    void SetStarted(Objective& obj) const
    {
        if (obj.IsStarted()) return;
        obj.start_point = NowMs();
        obj.start = obj.start_point - run_start;
        obj.status = Status::Started;
    }

    bool SetDone(Objective& obj) const
    {
        if (obj.status == Status::Completed) return false;
        if (obj.done == kUnknown) obj.done = NowMs() - run_start;
        if (obj.start != kUnknown) obj.duration = obj.done - obj.start;
        obj.status = Status::Completed;
        for (auto* child : obj.children) SetDone(*child);
        return true;
    }

    uint32_t Duration()
    {
        if (generic && active && !objectives.empty() && objectives.front()->IsDone()) return duration = objectives.front()->done;
        if (active) return duration = NowMs() - run_start;
        if (duration != kUnknown) return duration;
        uint32_t last = 0;
        for (const auto& obj : objectives) {
            if (!obj->IsDone()) return kUnknown;
            last = std::max(last, obj->done);
        }
        return objectives.empty() ? kUnknown : last;
    }

    void Stop()
    {
        duration = Duration();
        active = false;
        for (auto& obj : objectives) {
            if (obj->status == Status::Started || obj->status == Status::Failed) {
                if (generic && !defeated) {
                    // Leaving a map normally is not a failure; only the whole-run entry gets an end time.
                    if (obj.get() == objectives.front().get()) SetDone(*obj);
                    continue;
                }
                obj->status = Status::Failed;
                failed = true;
            }
        }
    }

    bool CheckDone()
    {
        if (std::ranges::any_of(objectives, [](const auto& o) { return o->done == kUnknown; })) return false;
        uint32_t latest = Duration();
        for (const auto& obj : objectives) latest = std::max(latest, obj->done);
        duration = latest;
        active = false;
        return true;
    }

    // Returns true when a split happened and the run just completed.
    bool Dispatch(EventType type, uint32_t id1, uint32_t id2, const wchar_t* msg)
    {
        const auto matches = [&](const ObjectiveEvent& e) {
            if (e.type != type) return false;
            if (type == EventType::ServerMessage || type == EventType::DisplayDialogue) {
                return MessageMatches(msg, id1, e.message, e.id1);
            }
            if (id1 != 0 && id1 != e.id1) return false;
            if (id2 != 0 && id2 != e.id2) return false;
            return true;
        };
        const auto first_to_complete = [](const Objective& obj, size_t i) -> size_t {
            if (obj.completes_previous == -1) return 0;
            return i >= static_cast<size_t>(obj.completes_previous) ? i - obj.completes_previous : 0;
        };

        bool finished_something = false;
        for (size_t i = 0; i < objectives.size(); ++i) {
            Objective& obj = *objectives[i];
            if (obj.IsDone()) continue;
            if (!obj.IsStarted() && std::ranges::any_of(obj.start_events, matches)) {
                SetStarted(obj);
                for (size_t j = first_to_complete(obj, i); j < i; ++j) SetDone(*objectives[j]);
            }
            if (std::ranges::any_of(obj.end_events, matches)) {
                SetDone(obj);
                for (size_t j = first_to_complete(obj, i); j < i; ++j) SetDone(*objectives[j]);
                finished_something = true;
            }
        }
        return finished_something && CheckDone();
    }

    SavedRun ToSaved()
    {
        SavedRun out{Name(), run_start, system_time, {}, Duration()};
        for (const auto& obj : objectives) {
            obj->ResolveName();
            if (generic && obj.get() == objectives.front().get() && !Name().empty()) obj->name = Name();
            out.objectives.push_back({obj->name, static_cast<uint32_t>(obj->status), obj->start, obj->done,
                                      static_cast<uint32_t>(obj->indent), obj->Duration()});
        }
        return out;
    }

    static std::unique_ptr<ObjectiveSet> FromSaved(const SavedRun& json)
    {
        auto set = std::make_unique<ObjectiveSet>();
        set->active = false;
        set->system_time = json.utc_start;
        set->name = json.name;
        set->run_start = json.instance_start;
        if (json.duration) set->duration = *json.duration;
        for (const auto& o : json.objectives) {
            auto obj = std::make_unique<Objective>(o.name);
            obj->status = static_cast<Status>(std::min<uint32_t>(o.status, 3));
            obj->start = o.start;
            obj->done = o.done;
            if (o.indent) obj->indent = static_cast<int>(*o.indent);
            if (o.duration) obj->duration = *o.duration;
            set->objectives.push_back(std::move(obj));
        }
        set->Stop();
        return set;
    }
};

std::filesystem::path RunsDir()
{
    return paths::SettingsDir() / "runs";
}

std::string RunFileName(uint32_t system_time)
{
    const auto tt = static_cast<std::time_t>(system_time);
    std::tm utc{};
    gmtime_s(&utc, &tt);
    return std::format("ObjectiveTimerRuns_{:04}-{:02}-{:02}.json", utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday);
}

std::string StartTimeText(uint32_t system_time)
{
    static const char* months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const auto tt = static_cast<std::time_t>(system_time);
    std::tm then{};
    localtime_s(&then, &tt);
    const auto now_tt = std::time(nullptr);
    std::tm now{};
    localtime_s(&now, &now_tt);
    std::string text;
    if (then.tm_yday != now.tm_yday || then.tm_year != now.tm_year) text = std::format("{} {:02}, ", months[then.tm_mon], then.tm_mday);
    return text + std::format("{:02}:{:02}", then.tm_hour, then.tm_min);
}

bool StartedToday(uint32_t system_time)
{
    const auto tt = static_cast<std::time_t>(system_time);
    std::tm then{};
    localtime_s(&then, &tt);
    const auto now_tt = std::time(nullptr);
    std::tm now{};
    localtime_s(&now, &now_tt);
    return then.tm_yday == now.tm_yday && then.tm_year == now.tm_year;
}

class InstanceTimerModule final : public sdk::ModuleBase<InstanceTimerSettings> {
public:
    InstanceTimerModule() : ModuleBase("instance_timer") {}

    void OnSettingsLoaded() override
    {
        if (!runs_loaded_) {
            runs_loaded_ = true;
            LoadRuns();
        }
    }

    void __cdecl Initialize() override
    {
        if (!runs_loaded_) {
            runs_loaded_ = true;
            LoadRuns();
        }
        using namespace GW::Packet::StoC;

        GW::StoC::RegisterPacketCallback<PartyDefeated>(&stoc_hook_, [this](GW::HookStatus*, PartyDefeated*) {
            if (current_) current_->defeated = true;
            StopCurrent();
        });
        // DoA: the cave waves start with this NPC line.
        GW::StoC::RegisterPacketCallback<DisplayDialogue>(&stoc_hook_, [this](GW::HookStatus*, const DisplayDialogue* packet) {
            if (GW::Map::GetMapID() == MapID::Domain_of_Anguish && packet->message[1] == 0x5765) cave_start_ = GW::Map::GetInstanceTime();
        });
        GW::StoC::RegisterPacketCallback<MapLoaded>(
            &stoc_hook_,
            [this](GW::HookStatus*, MapLoaded*) {
                cave_start_ = 0;
                deep_start_.reset();
            },
            0x8000);
        GW::StoC::RegisterPacketCallback<VanquishComplete>(&stoc_hook_, [this](GW::HookStatus*, VanquishComplete*) {
            auto* set = Current();
            if (!set || !set->generic || set->objectives.empty()) return;
            set->SetDone(*set->objectives.front());
            runs_dirty_ = true;
        });
        GW::StoC::RegisterPostPacketCallback<InstanceLoadInfo>(&stoc_hook_, [this](GW::HookStatus*, const InstanceLoadInfo* p) {
            load_info_ = *p;
            TryStartRun();
            const auto* ch = GW::GetCharContext();
            if (current_ && (!ch || current_->character_name != ch->player_name)) StopCurrent();
        });
        GW::StoC::RegisterPostPacketCallback<InstanceLoadFile>(&stoc_hook_, [this](GW::HookStatus*, const InstanceLoadFile* p) {
            load_file_ = *p;
            TryStartRun();
        });
        GW::StoC::RegisterPostPacketCallback<InstanceTimer>(&stoc_hook_, [this](GW::HookStatus*, const InstanceTimer* p) {
            load_timer_ = *p;
            TryStartRun();
        });
        GW::StoC::RegisterPacketCallback<GameSrvTransfer>(
            &stoc_hook_,
            [this](GW::HookStatus*, GameSrvTransfer* p) {
                const GW::AreaInfo* info = GW::Map::GetMapInfo(static_cast<MapID>(p->map_id));
                if (!info) return;
                const bool new_in_dungeon = info->type == GW::RegionType::Dungeon;
                if ((in_dungeon_ && !new_in_dungeon) || !p->is_explorable) StopCurrent();
                in_dungeon_ = new_in_dungeon;
                Dispatch(EventType::InstanceEnd, leaving_map_, 0, nullptr);
                leaving_map_ = p->map_id;
                load_info_.reset();
                load_file_.reset();
                load_timer_.reset();
                load_pending_ = true;
            },
            -5);
        GW::StoC::RegisterPacketCallback<MessageServer>(&stoc_hook_, [this](GW::HookStatus*, MessageServer*) {
            const auto* game = GW::GetGameContext();
            if (!game || !game->world) return;
            const auto& buffer = game->world->message_buff;
            if (!buffer.valid() || !buffer.size()) return;
            const wchar_t* msg = buffer.begin();
            Dispatch(EventType::ServerMessage, static_cast<uint32_t>(wcslen(msg)), 0, msg);
        });
        GW::StoC::RegisterPacketCallback<DisplayDialogue>(&stoc_hook_, [this](GW::HookStatus*, const DisplayDialogue* p) {
            Dispatch(EventType::DisplayDialogue, static_cast<uint32_t>(wcsnlen(p->message, 122)), 0, p->message);
        });
        GW::UI::RegisterUIMessageCallback(
            &ui_hook_, GW::UI::UIMessage::kWriteToChatLogWithSender,
            [this](GW::HookStatus*, GW::UI::UIMessage, void* wparam, void*) {
                const auto* packet = static_cast<GW::UI::UIPacket::kWriteToChatLogWithSender*>(wparam);
                if (packet && packet->message) {
                    Dispatch(EventType::DisplayDialogue, static_cast<uint32_t>(wcslen(packet->message)), 0, packet->message);
                }
            },
            0x4000);
        GW::StoC::RegisterPacketCallback<ManipulateMapObject>(&stoc_hook_, [this](GW::HookStatus*, const ManipulateMapObject* p) {
            if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Explorable) return;
            if (p->animation_type == 16 && p->animation_stage == 2) Dispatch(EventType::DoorOpen, p->object_id, 0, nullptr);
            else if (p->animation_type == 3 && p->animation_stage == 2) Dispatch(EventType::DoorClose, p->object_id, 0, nullptr);
        });
        GW::StoC::RegisterPacketCallback<ObjectiveUpdateName>(&stoc_hook_, [this](GW::HookStatus*, const ObjectiveUpdateName* p) {
            AddGenericObjective(p->objective_id, p->objective_name);
            Dispatch(EventType::ObjectiveStarted, p->objective_id, 0, nullptr);
        });
        GW::StoC::RegisterPacketCallback<ObjectiveDone>(&stoc_hook_, [this](GW::HookStatus*, const ObjectiveDone* p) {
            Dispatch(EventType::ObjectiveDone, p->objective_id, 0, nullptr);
            CompleteGenericIfDone();
        });
        GW::StoC::RegisterPacketCallback<AgentUpdateAllegiance>(&stoc_hook_, [this](GW::HookStatus*, const AgentUpdateAllegiance* p) {
            const GW::Agent* agent = GW::Agents::GetAgentByID(p->agent_id);
            const GW::AgentLiving* living = agent ? agent->GetAsAgentLiving() : nullptr;
            if (living) Dispatch(EventType::AgentUpdateAllegiance, living->player_number, p->allegiance_bits, nullptr);
        });
        GW::StoC::RegisterPacketCallback<DoACompleteZone>(&stoc_hook_, [this](GW::HookStatus*, const DoACompleteZone* p) {
            if (p->message[0] == 0x8101) Dispatch(EventType::DoaCompleteZone, p->message[1], 0, nullptr);
        });
        GW::StoC::RegisterPacketCallback(&stoc_hook_, GAME_SMSG_INSTANCE_COUNTDOWN, [this](GW::HookStatus*, PacketBase*) {
            Dispatch(EventType::CountdownStart, static_cast<uint32_t>(GW::Map::GetMapID()), 0, nullptr);
        });
        GW::StoC::RegisterPacketCallback<DungeonReward>(&stoc_hook_, [this](GW::HookStatus*, DungeonReward*) {
            if (!current_ || !current_->active) return;
            Dispatch(EventType::DungeonReward, 0, 0, nullptr);
            if (!current_->objectives.empty()) {
                current_->SetDone(*current_->objectives.back());
                FinishIfDone(current_->CheckDone());
            }
        });
    }

    void __cdecl Terminate() override
    {
        GW::StoC::RemoveCallbacks(&stoc_hook_);
        GW::UI::RemoveUIMessageCallback(&ui_hook_);
        SaveRuns();
    }

    void __cdecl Update(float) override
    {
        if (runs_dirty_ && GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading) SaveRuns();
    }

    void __cdecl Draw(bool* visible) override
    {
        if (*visible) DrawTimerWidget();
        if (settings_.show_splits_window) DrawMainWindow();
        if (settings_.show_current_run_window && current_) DrawCurrentRunWindow();
    }

    void __cdecl DrawSettings() override
    {
        bool changed = ImGui::Checkbox(TR("Show milliseconds"), &settings_.milliseconds);
        changed |= ImGui::Checkbox(TR("Hide in outposts"), &settings_.hide_in_outposts);
        changed |= ImGui::SliderFloat(TR("Size"), &settings_.size, 12.0f, 72.0f, TR("%.0f px"));
        changed |= ui::CheckboxHelp(TR("Show current objective"), &settings_.show_current_objective,
                                    TR("Under the timer: the objective in progress and its time."));

        ImGui::SeparatorText(TR("Area timers"));
        changed |= ImGui::SliderFloat(TR("Area timer size"), &settings_.extra_size, 0.0f, 48.0f, settings_.extra_size > 0.0f ? TR("%.0f px") : "hidden");
        ui::HelpTooltip(TR("0 hides all area timers."));
        changed |= ui::CheckboxHelp(TR("Deep aspects"), &settings_.show_deep_timer,
                                    TR("The Deep: seconds until the next Exhaustion, Depletion or Scorpion aspect pulse."));
        changed |= ui::CheckboxHelp(TR("Urgoz doors"), &settings_.show_urgoz_timer,
                                    TR("Urgoz's Warren: whether the doors are open and the seconds until they switch."));
        changed |= ui::CheckboxHelp(TR("DoA cave waves"), &settings_.show_doa_timer,
                                    TR("Domain of Anguish: wave number and seconds until the next cave wave."));
        changed |= ui::CheckboxHelp(TR("Dungeon traps"), &settings_.show_dungeon_traps_timer,
                                    TR("Eye of the North dungeons: seconds until fire, ice and poison jets switch on or off."));
        changed |= ui::CheckboxHelp(TR("Spirit timers"), &settings_.show_spirit_timers, TR("Seconds until the chosen spirits' effects on you end."));
        if (settings_.show_spirit_timers) {
            ImGui::Indent();
            if (ImGui::BeginTable("##spirits", 3)) {
                for (const auto& spirit : kSpiritEffects) {
                    ImGui::TableNextColumn();
                    const auto id = static_cast<uint32_t>(spirit.skill);
                    bool on = std::ranges::find(settings_.spirit_timers, id) != settings_.spirit_timers.end();
                    if (ImGui::Checkbox(spirit.name, &on)) {
                        if (on) settings_.spirit_timers.push_back(id);
                        else std::erase(settings_.spirit_timers, id);
                        changed = true;
                    }
                }
                ImGui::EndTable();
            }
            ImGui::Unindent();
        }

        ImGui::SeparatorText(TR("Splits"));
        changed |= ui::CheckboxHelp(TR("Show splits window"), &settings_.show_splits_window,
                                    TR("A window with the objective times of every run, with history. Click an objective to post its times to party chat."));
        changed |= ImGui::Checkbox(TR("Show second decimal"), &settings_.show_decimal);
        changed |= ImGui::Checkbox(TR("Show 'Start' column"), &settings_.show_start_column);
        changed |= ImGui::Checkbox(TR("Show 'End' column"), &settings_.show_end_column);
        changed |= ImGui::Checkbox(TR("Show 'Time' column"), &settings_.show_time_column);
        changed |= ui::CheckboxHelp(TR("Show detailed objectives"), &settings_.show_detailed_objectives,
                                    TR("Currently only affects DoA objectives. Applies to the next run."));
        changed |= ImGui::Checkbox(TR("Show run start date/time"), &settings_.show_start_date_time);
        changed |= ui::CheckboxHelp(TR("Show current run in separate window"), &settings_.show_current_run_window,
                                    TR("A second window that only lists the objectives of the run in progress."));
        if (ui::CheckboxHelp(TR("Save/Load runs to disk"), &settings_.save_to_disk,
                             TR("Keep a record of your runs in JSON format on disk and load past runs when starting."))) {
            changed = true;
            SaveRuns();
        }
        changed |= ui::CheckboxHelp(TR("Show past runs"), &settings_.show_past_runs, TR("Also list runs from previous days in the window."));
        changed |= ui::CheckboxHelp(TR("Automatic /age on completion"), &settings_.auto_send_age,
                                    TR("As soon as the final objective is complete, send /age to get the server-side completion time."));
        ImGui::TextDisabled(TR("Every mission and explorable area is timed; DoA, FoW, UW, Deep, Urgoz and dungeons get split times per objective. LiveSplit is not supported yet."));
        if (changed) RequestSave();
    }

private:
    ObjectiveSet* Current() const { return current_ && current_->active ? current_ : nullptr; }

    void Dispatch(EventType type, uint32_t id1, uint32_t id2, const wchar_t* msg)
    {
        auto* set = Current();
        if (!set) return;
        FinishIfDone(set->Dispatch(type, id1, id2, msg));
    }

    void FinishIfDone(bool finished)
    {
        if (!finished) return;
        runs_dirty_ = true;
        if (settings_.auto_send_age) GW::Chat::SendChat('/', "age");
    }

    void StopCurrent()
    {
        if (current_) current_->Stop();
        current_ = nullptr;
        runs_dirty_ = true;
    }

    void TryStartRun()
    {
        if (!load_pending_ || !load_info_ || !load_file_ || !load_timer_) return;
        load_pending_ = false;
        bool started = false;
        if (load_info_->is_explorable) started = StartForMap(static_cast<MapID>(load_info_->map_id));
        if (load_file_->map_fileID == kDoaMapFile) {
            StartDoa(load_file_->spawn_point);
            started = true;
        }
        if (!started && load_info_->is_explorable && !load_info_->is_observer) StartGeneric(static_cast<MapID>(load_info_->map_id));
        if (load_info_->is_explorable) Dispatch(EventType::InstanceLoadInfo, load_info_->map_id, 0, nullptr);
    }

    ObjectiveSet* NewSet(MapID map)
    {
        auto set = std::make_unique<ObjectiveSet>();
        set->name_map = static_cast<uint32_t>(map);
        set->Name();
        set->run_start = NowMs() - GW::Map::GetInstanceTime();
        set->ui_id = next_ui_id_++;
        if (const auto* ch = GW::GetCharContext()) set->character_name = ch->player_name;
        return set.release();
    }

    void Commit(ObjectiveSet* raw)
    {
        std::unique_ptr<ObjectiveSet> set(raw);
        for (auto& [_, other] : runs_) {
            other->Stop();
            other->collapse_once = true;
        }
        uint32_t key = set->system_time;
        while (runs_.contains(key)) ++key;
        set->system_time = key;
        current_ = set.get();
        runs_.emplace(key, std::move(set));
        runs_dirty_ = true;
    }

    void StartDungeon(const std::vector<MapID>& levels, uint32_t boss_model = 0)
    {
        auto* set = NewSet(levels[0]);
        for (size_t i = 0; i < levels.size(); ++i) {
            set->AddAfterAll(std::format("Level {}", i + 1))->OnStart(EventType::InstanceLoadInfo, static_cast<uint32_t>(levels[i]));
        }
        set->SetStarted(*set->objectives.front());
        set->objectives.back()->OnEnd(EventType::DungeonReward);
        if (boss_model) set->objectives.back()->OnEnd(EventType::AgentUpdateAllegiance, boss_model, kNonCombatBits);
        Commit(set);
    }

    bool StartForMap(MapID map)
    {
        bool started = true;
        switch (map) {
            case MapID::Urgozs_Warren: StartUrgoz(); break;
            case MapID::The_Deep: StartDeep(); break;
            case MapID::The_Fissure_of_Woe: StartFow(); break;
            case MapID::The_Underworld: StartUw(); break;
            case MapID::Ooze_Pit: StartDungeon({MapID::Ooze_Pit}); break;
            case MapID::Fronis_Irontoes_Lair_mission: StartDungeon({MapID::Fronis_Irontoes_Lair_mission}); break;
            case MapID::Secret_Lair_of_the_Snowmen: StartDungeon({MapID::Secret_Lair_of_the_Snowmen}); break;
            case MapID::Slavers_Exile_Level_5: StartDungeon({MapID::Slavers_Exile_Level_5}); break;
            case MapID::Sepulchre_of_Dragrimmar_Level_1:
                StartDungeon({MapID::Sepulchre_of_Dragrimmar_Level_1, MapID::Sepulchre_of_Dragrimmar_Level_2});
                break;
            case MapID::Bogroot_Growths_Level_1: StartDungeon({MapID::Bogroot_Growths_Level_1, MapID::Bogroot_Growths_Level_2}); break;
            case MapID::Arachnis_Haunt_Level_1: StartDungeon({MapID::Arachnis_Haunt_Level_1, MapID::Arachnis_Haunt_Level_2}); break;
            case MapID::Catacombs_of_Kathandrax_Level_1:
                StartDungeon({MapID::Catacombs_of_Kathandrax_Level_1, MapID::Catacombs_of_Kathandrax_Level_2, MapID::Catacombs_of_Kathandrax_Level_3});
                break;
            case MapID::Rragars_Menagerie_Level_1:
                StartDungeon({MapID::Rragars_Menagerie_Level_1, MapID::Rragars_Menagerie_Level_2, MapID::Rragars_Menagerie_Level_3});
                break;
            case MapID::Cathedral_of_Flames_Level_1:
                StartDungeon({MapID::Cathedral_of_Flames_Level_1, MapID::Cathedral_of_Flames_Level_2, MapID::Cathedral_of_Flames_Level_3});
                break;
            case MapID::Darkrime_Delves_Level_1:
                StartDungeon({MapID::Darkrime_Delves_Level_1, MapID::Darkrime_Delves_Level_2, MapID::Darkrime_Delves_Level_3});
                break;
            case MapID::Ravens_Point_Level_1:
                StartDungeon({MapID::Ravens_Point_Level_1, MapID::Ravens_Point_Level_2, MapID::Ravens_Point_Level_3});
                break;
            case MapID::Vloxen_Excavations_Level_1:
                StartDungeon({MapID::Vloxen_Excavations_Level_1, MapID::Vloxen_Excavations_Level_2, MapID::Vloxen_Excavations_Level_3});
                break;
            case MapID::Bloodstone_Caves_Level_1:
                StartDungeon({MapID::Bloodstone_Caves_Level_1, MapID::Bloodstone_Caves_Level_2, MapID::Bloodstone_Caves_Level_3});
                break;
            case MapID::Shards_of_Orr_Level_1:
                StartDungeon({MapID::Shards_of_Orr_Level_1, MapID::Shards_of_Orr_Level_2, MapID::Shards_of_Orr_Level_3});
                break;
            case MapID::Oolas_Lab_Level_1: StartDungeon({MapID::Oolas_Lab_Level_1, MapID::Oolas_Lab_Level_2, MapID::Oolas_Lab_Level_3}); break;
            case MapID::Heart_of_the_Shiverpeaks_Level_1:
                StartDungeon({MapID::Heart_of_the_Shiverpeaks_Level_1, MapID::Heart_of_the_Shiverpeaks_Level_2, MapID::Heart_of_the_Shiverpeaks_Level_3});
                break;
            case MapID::Forsaken_Tunnels_Level1:
                StartDungeon({MapID::Forsaken_Tunnels_Level1, MapID::Forsaken_Tunnels_Level2, MapID::Forsaken_Tunnels_Level3});
                break;
            case MapID::Forsaken_Tunnels_Presearing_Level1:
                StartDungeon({MapID::Forsaken_Tunnels_Presearing_Level1, MapID::Forsaken_Tunnels_Presearing_Level2,
                              MapID::Forsaken_Tunnels_Presearing_Level3});
                break;
            case MapID::Frostmaws_Burrows_Level_1:
                StartDungeon({MapID::Frostmaws_Burrows_Level_1, MapID::Frostmaws_Burrows_Level_2, MapID::Frostmaws_Burrows_Level_3,
                              MapID::Frostmaws_Burrows_Level_4, MapID::Frostmaws_Burrows_Level_5});
                break;
            case MapID::The_Underworld_PvP: {
                const GW::AreaInfo* info = GW::Map::GetCurrentMapInfo();
                if (info && info->type == GW::RegionType::ExplorableZone) StartTombOfPrimevalKings();
                else started = false;
                break;
            }
            default: started = false; break;
        }
        return started;
    }

    void StartTombOfPrimevalKings()
    {
        auto* set = NewSet(MapID::Tomb_of_the_Primeval_Kings);
        const MapID stages[] = {MapID::The_Underworld_PvP, MapID::Scarred_Earth, MapID::The_Courtyard, MapID::The_Hall_of_Heroes};
        const char* stage_names[] = {"The Underworld", "Scarred Earth", "The Courtyard", "The Hall of Heroes"};
        for (size_t i = 0; i < std::size(stages); ++i) {
            const auto& decoded = game_text::MapName(static_cast<uint32_t>(stages[i]));
            auto* obj = set->Add(decoded.empty() ? stage_names[i] : decoded);
            obj->OnStart(EventType::InstanceLoadInfo, static_cast<uint32_t>(stages[i]));
            obj->OnEnd(EventType::CountdownStart, static_cast<uint32_t>(stages[i]));
            if (i == 0) set->SetStarted(*obj);
        }
        Commit(set);
    }

    void StartUrgoz()
    {
        auto* set = NewSet(MapID::Urgozs_Warren);
        set->SetStarted(*set->Add("Zone 1 | Weakness"));
        set->AddAfterAll("Zone 2 | Life Drain")->OnStart(EventType::DoorOpen, 45420);
        set->AddAfterAll("Zone 3 | Levers")->OnStart(EventType::DoorOpen, 11692);
        set->AddAfterAll("Zone 4 | Bridge Wolves")->OnStart(EventType::DoorOpen, 54552);
        set->AddAfterAll("Zone 5 | More Wolves")->OnStart(EventType::DoorOpen, 1760);
        set->AddAfterAll("Zone 6 | Energy Drain")->OnStart(EventType::DoorOpen, 40330);
        set->AddAfterAll("Zone 7 | Exhaustion")->OnStart(EventType::DoorOpen, 60114);
        set->AddAfterAll("Zone 8 | Pillars")->OnStart(EventType::DoorOpen, 37191);
        set->AddAfterAll("Zone 9 | Blood Drinkers")->OnStart(EventType::DoorOpen, 35500);
        set->AddAfterAll("Zone 10 | Bridge")->OnStart(EventType::DoorOpen, 34278);
        set->AddAfterAll("Zone 11 | Urgoz")
            ->OnStart(EventType::DoorOpen, 15529)
            ->OnStart(EventType::DoorOpen, 45631)
            ->OnStart(EventType::DoorOpen, 53071)
            ->OnEndMsg(EventType::ServerMessage, 6, std::wstring(L"\x6C9C\x0\x0\x0\x0\x2810", 6))
            ->OnEndMsg(EventType::ServerMessage, 6, std::wstring(L"\x6C9C\x0\x0\x0\x0\x1488", 6));
        Commit(set);
    }

    void StartDeep()
    {
        auto* set = NewSet(MapID::The_Deep);
        const auto early_room = [&](const char* name, uint32_t a, uint32_t b) {
            auto* obj = set->Add(name);
            set->SetStarted(*obj);
            obj->OnEnd(EventType::DoorOpen, a)->OnEnd(EventType::DoorOpen, b);
        };
        early_room("Room 1 | Soothing", DeepRoom1A, DeepRoom1B);
        early_room("Room 2 | Death", DeepRoom2A, DeepRoom2B);
        early_room("Room 3 | Surrender", DeepRoom3A, DeepRoom3B);
        early_room("Room 4 | Exposure", DeepRoom4A, DeepRoom4B);
        auto* pain = set->Add("Room 5 | Pain");
        for (const auto door : {DeepRoom1A, DeepRoom1B, DeepRoom2A, DeepRoom2B, DeepRoom3A, DeepRoom3B, DeepRoom4A, DeepRoom4B}) {
            pain->OnStart(EventType::DoorOpen, door);
        }
        set->AddAfterAll("Room 6 | Lethargy")->OnStart(EventType::DoorOpen, DeepRoom5);
        set->AddAfterAll("Room 7 | Depletion")->OnStart(EventType::DoorOpen, DeepRoom6);
        set->AddAfterAll("Room 8-9 | Failure/Shadows")->OnStart(EventType::DoorOpen, DeepRoom7);
        set->AddAfterAll("Room 10 | Scorpion")->OnStartMsg(EventType::DisplayDialogue, 4, L"\x5339\xA7BA\xC67B\x5D81");
        set->AddAfterAll("Room 11 | Fear")->OnStart(EventType::DoorOpen, DeepRoom11);
        set->AddAfterAll("Room 12 | Depletion")->OnStartMsg(EventType::DisplayDialogue, 4, L"\x533A\xED06\x815D\x5FFB");
        set->AddAfterAll("Room 13-14 | Decay/Torment")->OnStartMsg(EventType::DisplayDialogue, 4, L"\x533B\xCAA6\xFDA9\x3277");
        set->AddAfterAll("Room 15 | Kanaxai")
            ->OnStartMsg(EventType::DisplayDialogue, 4, L"\x533D\x9EB1\x8BEE\x2637")
            ->OnEndMsg(EventType::ServerMessage, 6, std::wstring(L"\x6D4D\x0\x0\x0\x0\x2810", 6))
            ->OnEndMsg(EventType::ServerMessage, 6, std::wstring(L"\x6D4D\x0\x0\x0\x0\x1488", 6));
        Commit(set);
    }

    void StartFow()
    {
        auto* set = NewSet(MapID::The_Fissure_of_Woe);
        set->AddQuest("ToC", 309);
        set->AddQuest("Wailing Lord", 310);
        set->AddQuest("Griffons", 311);
        set->AddQuest("Defend", 312);
        set->AddQuest("Forge", 313);
        set->AddQuest("Menzies", 314);
        set->AddQuest("Restore", 315);
        set->AddQuest("Khobay", 316);
        set->AddQuest("ToS", 317);
        set->AddQuest("Burning Forest", 318);
        set->AddQuest("The Hunt", 319);
        Commit(set);
    }

    void StartUw()
    {
        auto* set = NewSet(MapID::The_Underworld);
        set->AddQuest("Chamber", 146);
        set->AddQuest("Restore", 147);
        set->AddQuest("Escort", 148);
        set->AddQuest("UWG", 149);
        set->AddQuest("Vale", 150);
        set->AddQuest("Waste", 151);
        set->AddQuest("Pits", 152);
        set->AddQuest("Planes", 153);
        set->AddQuest("Mnts", 154);
        set->AddQuest("Pools", 155);
        set->Add("Dhuum")
            ->OnStart(EventType::AgentUpdateAllegiance, GW::Constants::ModelID::UW::Dhuum, 0x6D6F6E31)
            ->OnEnd(EventType::ObjectiveDone, 157);
        Commit(set);
    }

    void StartDoa(GW::Vec2f spawn)
    {
        constexpr int areas = 4;
        const auto dist = [&](float x, float y) { return std::hypot(spawn.x - x, spawn.y - y); };
        const GW::Vec2f area_spawns[areas] = {{-10514, 15231}, {-18575, -8833}, {364, -10445}, {16034, 1244}};
        double best = dist(-3931, -6214);
        int starting = -1;
        for (int i = 0; i < areas; ++i) {
            const double d = dist(area_spawns[i].x, area_spawns[i].y);
            if (d < best) {
                best = d;
                starting = i;
            }
        }
        if (starting == -1) return;

        auto* set = NewSet(MapID::Domain_of_Anguish);
        const bool detailed = settings_.show_detailed_objectives;
        const auto child = [&](Objective* parent, const char* name, int completes) {
            return set->AddChild(parent, set->Add(name, completes));
        };

        const std::function<void()> builders[areas] = {
            [&] {
                auto* p = set->AddAfterAll("Foundry")
                              ->OnStart(EventType::DoaCompleteZone, Gloom)
                              ->OnStart(EventType::DoorOpen, DoaFoundryEntrance)
                              ->OnEnd(EventType::DoaCompleteZone, Foundry);
                if (!detailed) return;
                child(p, "Room 1", 0)->OnStart(EventType::DoorClose, DoaFoundryEntrance)->OnEnd(EventType::DoorOpen, DoaFoundryR1R2);
                child(p, "Room 2", 1)->OnStart(EventType::DoorClose, DoaFoundryR1R2)->OnEnd(EventType::DoorOpen, DoaFoundryR2R3);
                child(p, "Room 3", 2)->OnStart(EventType::DoorClose, DoaFoundryR2R3)->OnEnd(EventType::DoorOpen, DoaFoundryR3R4);
                child(p, "Room 4", 3)->OnStart(EventType::DoorClose, DoaFoundryR3R4)->OnEnd(EventType::DoorOpen, DoaFoundryR4R5);
                child(p, "Black Beast", 4)->OnStart(EventType::DoorOpen, DoaFoundryR5Bb)->OnEnd(EventType::AgentUpdateAllegiance, 5221, kNonCombatBits);
                child(p, "Fury", 5)->OnStartMsg(EventType::DisplayDialogue, 4, L"\x8101\x273D\x98DB\xB91A")->OnEnd(EventType::DoaCompleteZone, Foundry);
            },
            [&] {
                auto* p = set->AddAfterAll("City")->OnStart(EventType::DoaCompleteZone, Foundry)->OnEnd(EventType::DoaCompleteZone, City);
                if (!detailed) return;
                child(p, "Outside", 0)->OnStart(EventType::DoorOpen, DoaCityEntrance)->OnEnd(EventType::DoorOpen, DoaCityWall);
                child(p, "Inside", 1)->OnStart(EventType::DoorOpen, DoaCityWall)->OnEnd(EventType::DoaCompleteZone, City);
            },
            [&] {
                auto* p = set->AddAfterAll("Veil")->OnStart(EventType::DoaCompleteZone, City)->OnEnd(EventType::DoaCompleteZone, Veil);
                if (!detailed) return;
                child(p, "360", 0)
                    ->OnStart(EventType::DoorOpen, DoaVeil360Left)
                    ->OnStart(EventType::DoorOpen, DoaVeil360Middle)
                    ->OnStart(EventType::DoorOpen, DoaVeil360Right);
                child(p, "Underlords", 1)->OnStart(EventType::DoorOpen, DoaVeilRanger)->OnStart(EventType::DoorOpen, DoaVeilDerv);
                child(p, "Lords", 2)
                    ->OnStart(EventType::DoorOpen, DoaVeilGloom)
                    ->OnStart(EventType::DoorOpen, DoaVeilMonk)
                    ->OnStart(EventType::DoorOpen, DoaVeilEle)
                    ->OnStart(EventType::DoorOpen, DoaVeilMes)
                    ->OnStart(EventType::DoorOpen, DoaVeilNecro);
                child(p, "Tendrils", 3)->OnStartMsg(EventType::DisplayDialogue, 4, L"\x8101\x34C1\x9FA1\xED8F\x1BE4")->OnEnd(EventType::DoaCompleteZone, Veil);
            },
            [&] {
                auto* p = set->AddAfterAll("Gloom")->OnStart(EventType::DoaCompleteZone, Veil)->OnEnd(EventType::DoaCompleteZone, Gloom);
                if (!detailed) return;
                child(p, "Cave", 0)
                    ->OnStartMsg(EventType::DisplayDialogue, 4, L"\x8101\x5765\x9846\xA72B")
                    ->OnEndMsg(EventType::DisplayDialogue, 4, L"\x8101\x5767\xA547\xB2C2");
                child(p, "Darknesses", 1)->OnStartMsg(EventType::DisplayDialogue, 4, L"\x8101\x273B\xB5DB\x8B13")->OnEnd(EventType::DoaCompleteZone, Gloom);
            },
        };
        for (int i = 0; i < areas; ++i) builders[(starting + i) % areas]();

        set->SetStarted(*set->objectives.front());
        Commit(set);
    }

    // ---- area timers ----

    void CollectExtraTimers(std::vector<ExtraTimer>& out)
    {
        if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Explorable) {
            deep_start_.reset();
            return;
        }
        if (settings_.show_deep_timer) {
            if (auto t = DeepTimer()) out.push_back(std::move(*t));
        } else {
            deep_start_.reset();
        }
        if (settings_.show_urgoz_timer) {
            if (auto t = UrgozTimer()) out.push_back(std::move(*t));
        }
        if (settings_.show_doa_timer) {
            if (auto t = DoaTimer()) out.push_back(std::move(*t));
        }
        if (settings_.show_dungeon_traps_timer) {
            if (auto t = TrapTimer()) out.push_back(std::move(*t));
        }
        if (settings_.show_spirit_timers) SpiritTimers(out);
    }

    static std::optional<ExtraTimer> UrgozTimer()
    {
        if (!InExplorable(MapID::Urgozs_Warren)) return std::nullopt;
        const uint32_t time = GW::Map::GetInstanceTime() / 1000;
        const uint32_t phase = (time - 1) % 25;
        if (phase < 15) return ExtraTimer{std::format("Open - {}", 15 - phase), kGreen};
        return ExtraTimer{TRF("Closed - {}", 25 - phase), kRed};
    }

    std::optional<ExtraTimer> DeepTimer()
    {
        if (!InExplorable(MapID::The_Deep)) {
            deep_start_.reset();
            return std::nullopt;
        }
        const GW::EffectArray* effects = GW::Effects::GetPlayerEffects();
        const char* aspect = nullptr;
        if (effects) {
            for (const auto& effect : *effects) {
                switch (effect.skill_id) {
                    case SkillID::Aspect_of_Exhaustion: aspect = "Exhaustion"; break;
                    case SkillID::Aspect_of_Depletion_energy_loss: aspect = "Depletion"; break;
                    case SkillID::Scorpion_Aspect: aspect = "Scorpion"; break;
                    default: break;
                }
                if (aspect) break;
            }
        }
        if (!aspect) {
            deep_start_.reset();
            return std::nullopt;
        }
        const auto now = std::chrono::steady_clock::now();
        if (!deep_start_) deep_start_ = now;
        const long long diff = std::chrono::duration_cast<std::chrono::seconds>(now - *deep_start_).count();
        // Each aspect pulses every 30 s; a second and third aspect join after 100 and 200 s.
        long long timer = 30 - diff % 30;
        if (diff > 100) timer = std::min(timer, 30 - (diff - 100) % 30);
        if (diff > 200) timer = std::min(timer, 30 - (diff - 200) % 30);
        return ExtraTimer{std::format("{}: {}", aspect, timer), kWhite};
    }

    std::optional<ExtraTimer> DoaTimer() const
    {
        if (!InExplorable(MapID::Domain_of_Anguish) || cave_start_ == 0) return std::nullopt;
        const uint32_t time = GW::Map::GetInstanceTime();
        if (time < cave_start_) return std::nullopt;
        uint32_t since_wave = (time - cave_start_) / 1000;
        size_t wave = 0;
        for (; wave < kCaveSpawnIntervals.size(); ++wave) {
            if (since_wave < kCaveSpawnIntervals[wave]) break;
            since_wave -= kCaveSpawnIntervals[wave];
        }
        if (wave >= kCaveSpawnIntervals.size()) return std::nullopt;
        return ExtraTimer{TRF("Wave {}: {}", wave + 1, kCaveSpawnIntervals[wave] - since_wave), kWhite};
    }

    static std::optional<ExtraTimer> TrapTimer()
    {
        const char* trap = nullptr;
        switch (GW::Map::GetMapID()) {
            case MapID::Catacombs_of_Kathandrax_Level_1:
            case MapID::Catacombs_of_Kathandrax_Level_2:
            case MapID::Catacombs_of_Kathandrax_Level_3:
            case MapID::Bloodstone_Caves_Level_1:
            case MapID::Arachnis_Haunt_Level_2:
            case MapID::Oolas_Lab_Level_2: trap = "Fire Jet"; break;
            case MapID::Heart_of_the_Shiverpeaks_Level_3: trap = "Fire Spout"; break;
            case MapID::Shards_of_Orr_Level_3:
            case MapID::Cathedral_of_Flames_Level_3: trap = "Fire Trap"; break;
            case MapID::Sepulchre_of_Dragrimmar_Level_1:
            case MapID::Ravens_Point_Level_1:
            case MapID::Ravens_Point_Level_2:
            case MapID::Heart_of_the_Shiverpeaks_Level_1:
            case MapID::Darkrime_Delves_Level_2: trap = "Ice Jet"; break;
            case MapID::Darkrime_Delves_Level_1:
            case MapID::Secret_Lair_of_the_Snowmen: trap = "Ice Spout"; break;
            case MapID::Bogroot_Growths_Level_1:
            case MapID::Arachnis_Haunt_Level_1:
            case MapID::Shards_of_Orr_Level_1:
            case MapID::Shards_of_Orr_Level_2: trap = "Poison Jet"; break;
            case MapID::Bloodstone_Caves_Level_2: trap = "Poison Spout"; break;
            case MapID::Cathedral_of_Flames_Level_2:
            case MapID::Bloodstone_Caves_Level_3: trap = "Poison Trap"; break;
            default: return std::nullopt;
        }
        // Traps run a 20 s cycle: 10 s on, 10 s off.
        const uint32_t phase = GW::Map::GetInstanceTime() / 1000 % 20;
        if (phase < 10) return ExtraTimer{std::format("{}: {}", trap, 10 - phase), kGreen};
        return ExtraTimer{std::format("{}: {}", trap, 20 - phase), kRed};
    }

    void SpiritTimers(std::vector<ExtraTimer>& out) const
    {
        const GW::EffectArray* effects = GW::Effects::GetPlayerEffects();
        if (!effects) return;
        for (const auto& effect : *effects) {
            if (effect.duration <= 0.0f) continue;
            const auto id = static_cast<uint32_t>(effect.skill_id);
            if (std::ranges::find(settings_.spirit_timers, id) == settings_.spirit_timers.end()) continue;
            const auto spirit = std::ranges::find(kSpiritEffects, effect.skill_id, &SpiritEffect::skill);
            if (spirit == kSpiritEffects.end()) continue;
            out.push_back({std::format("{}: {}", spirit->name, effect.GetTimeRemaining() / 1000), kWhite});
        }
    }


    // ---- persistence ----

    void LoadRuns()
    {
        if (!settings_.save_to_disk) return;
        std::error_code ec;
        std::set<std::filesystem::path> files;
        for (const auto& entry : std::filesystem::directory_iterator(RunsDir(), ec)) {
            const auto name = entry.path().filename().string();
            if (name.starts_with("ObjectiveTimerRuns_") && entry.path().extension() == ".json") files.insert(entry.path());
        }
        for (auto it = files.rbegin(); it != files.rend() && runs_.size() < kMaxRunsInMemory; ++it) {
            std::vector<SavedRun> saved;
            if (!json::ReadFile(*it, saved)) continue;
            for (const auto& run : saved) {
                auto set = ObjectiveSet::FromSaved(run);
                if (runs_.contains(set->system_time)) continue;
                set->from_disk = true;
                set->collapse_once = true;
                set->ui_id = next_ui_id_++;
                runs_.emplace(set->system_time, std::move(set));
            }
        }
    }

    void SaveRuns()
    {
        if (!settings_.save_to_disk || runs_.empty()) {
            runs_dirty_ = false;
            return;
        }
        std::error_code ec;
        std::filesystem::create_directories(RunsDir(), ec);
        std::set<std::string> dirty_files;
        for (const auto& [_, set] : runs_) {
            if (!set->from_disk) dirty_files.insert(RunFileName(set->system_time));
        }
        for (const auto& file : dirty_files) {
            std::vector<SavedRun> saved;
            for (const auto& [_, set] : runs_) {
                if (RunFileName(set->system_time) == file) saved.push_back(set->ToSaved());
            }
            json::WriteFile(RunsDir() / file, saved);
        }
        runs_dirty_ = false;
    }

    // ---- ui ----

    const Objective* ActiveObjective() const
    {
        const auto* set = Current();
        if (!set) return nullptr;
        for (size_t i = set->objectives.size(); i-- > 0;) {
            if (set->generic && i == 0) break;
            if (set->objectives[i]->status == Status::Started) return set->objectives[i].get();
        }
        return nullptr;
    }

    void DrawTimerWidget()
    {
        if (!GW::Map::GetIsMapLoaded()) return;
        const auto type = GW::Map::GetInstanceType();
        if (type == GW::Constants::InstanceType::Loading) return;
        if (settings_.hide_in_outposts && type == GW::Constants::InstanceType::Outpost && !sdk::LayoutMode()) return;

        const uint32_t ms = GW::Map::GetInstanceTime();
        const uint32_t s = ms / 1000;
        std::string text = s >= 3600 ? std::format("{}:{:02}:{:02}", s / 3600, (s / 60) % 60, s % 60)
                                     : std::format("{:02}:{:02}", s / 60, s % 60);
        if (settings_.milliseconds) text += std::format(".{:03}", ms % 1000);

        std::vector<ExtraTimer> extras;
        if (settings_.show_current_objective) {
            if (const Objective* obj = ActiveObjective()) {
                extras.push_back({std::format("{}: {}", obj->name, FormatTime(obj->Duration(), settings_.show_decimal)), kWhite});
            }
        }
        if (settings_.extra_size > 0.0f) CollectExtraTimers(extras);

        const auto* vp = ImGui::GetMainViewport();
        if (sdk::BeginWidget("Instance Timer##gwr", ImVec2(vp->Size.x * 0.5f - 60.0f, 110.0f))) {
            sdk::OutlinedText(sdk::Host().font_bold, settings_.size, ui::color::Accent, text.c_str());
            for (const auto& extra : extras) {
                sdk::OutlinedText(sdk::Host().font_bold, settings_.extra_size, extra.color, extra.text.c_str());
            }
        }
        sdk::EndWidget();
    }

    void AddGenericObjective(uint32_t id, const wchar_t* encoded)
    {
        auto* set = Current();
        if (!set || !set->generic || set->objectives.empty()) return;
        for (auto& obj : set->objectives) {
            if (obj->quest_id == id) {
                if (encoded && *encoded) obj->encoded_name.assign(encoded, wcsnlen(encoded, 128));
                return;
            }
        }
        auto* obj = set->Add(TRF("Objective {}", set->objectives.size()));
        obj->quest_id = id;
        if (encoded && *encoded) obj->encoded_name.assign(encoded, wcsnlen(encoded, 128));
        obj->OnEnd(EventType::ObjectiveDone, id);
        set->SetStarted(*obj);
        // A new objective reopens a run that looked finished.
        Objective& main = *set->objectives.front();
        if (main.IsDone()) {
            main.done = kUnknown;
            main.status = Status::Started;
            main.start_point = NowMs() - (main.start == kUnknown ? 0 : main.start);
        }
    }

    // The mission is over once every objective the game announced is done.
    void CompleteGenericIfDone()
    {
        auto* set = Current();
        if (!set || !set->generic || set->objectives.size() < 2) return;
        for (size_t i = 1; i < set->objectives.size(); ++i) {
            if (!set->objectives[i]->IsDone()) return;
        }
        if (set->objectives.front()->IsDone()) return;
        set->SetDone(*set->objectives.front());
        FinishIfDone(true);
    }

    void StartGeneric(MapID map)
    {
        auto* set = NewSet(map);
        set->generic = true;
        auto* main = set->Add(set->Name().empty() ? std::string(TR("Run")) : set->Name());
        set->SetStarted(*main);
        Commit(set);
    }

    void DrawObjectives(ObjectiveSet& set)
    {
        const int columns = 1 + settings_.show_start_column + settings_.show_end_column + settings_.show_time_column;
        if (!ImGui::BeginTable("##objectives", columns, ImGuiTableFlags_SizingStretchProp)) return;
        const float time_width = ImGui::CalcTextSize("00:00.0").x + 12.0f * sdk::Scale();
        ImGui::TableSetupColumn("##name", ImGuiTableColumnFlags_WidthStretch);
        if (settings_.show_start_column) ImGui::TableSetupColumn("##start", ImGuiTableColumnFlags_WidthFixed, time_width);
        if (settings_.show_end_column) ImGui::TableSetupColumn("##end", ImGuiTableColumnFlags_WidthFixed, time_width);
        if (settings_.show_time_column) ImGui::TableSetupColumn("##time", ImGuiTableColumnFlags_WidthFixed, time_width);

        for (auto& objective : set.objectives) {
            Objective& obj = *objective;
            obj.ResolveName();
            if (set.generic && &obj == set.objectives.front().get() && !set.Name().empty()) obj.name = set.Name();
            ImGui::TableNextRow();
            ImGui::PushID(&obj);
            const ImU32 color = obj.status == Status::NotStarted ? ui::color::TextMuted
                                : obj.status == Status::Started  ? ui::color::Text
                                : obj.status == Status::Completed ? ui::color::Success
                                                                  : ui::color::Error;
            ImGui::PushStyleColor(ImGuiCol_Text, color);
            ImGui::TableNextColumn();
            ImGui::Indent(obj.indent * 12.0f * sdk::Scale());
            const auto start = obj.status >= Status::Started ? FormatTime(obj.start, settings_.show_decimal) : std::string("--:--");
            const auto end = obj.status >= Status::Completed ? FormatTime(obj.done, settings_.show_decimal) : std::string("--:--");
            const auto time = obj.status >= Status::Started ? FormatTime(obj.Duration(), settings_.show_decimal) : std::string("--:--");
            if (ImGui::Selectable(obj.name.c_str(), false)) {
                const auto line = std::format("[{}] ~ Start: {} ~ End: {} ~ Time: {}", obj.name, start, end, time);
                GW::Chat::SendChat('#', line.c_str());
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Click to send to party chat"));
            ImGui::Unindent(obj.indent * 12.0f * sdk::Scale());
            if (settings_.show_start_column) {
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(start.c_str());
            }
            if (settings_.show_end_column) {
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(end.c_str());
            }
            if (settings_.show_time_column) {
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(time.c_str());
            }
            ImGui::PopStyleColor();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    bool IsHidden(const ObjectiveSet& set) const
    {
        return !settings_.show_past_runs && set.from_disk && !StartedToday(set.system_time);
    }

    void DrawMainWindow()
    {
        const float s = sdk::Scale();
        ImGui::SetNextWindowSize(ImVec2(360 * s, 320 * s), ImGuiCond_FirstUseEver);
        bool window_open = true;
        if (ImGui::Begin(TR("Splits##gwr"), &window_open)) {
            if (runs_.empty()) {
                ImGui::TextWrapped("%s", TR("Enter a mission or explorable area to begin."));
            }
            std::optional<uint32_t> to_delete;
            for (auto it = runs_.rbegin(); it != runs_.rend(); ++it) {
                ObjectiveSet& set = *it->second;
                if (IsHidden(set)) continue;
                const auto duration = FormatTime(set.Duration(), settings_.show_decimal);
                const std::string failed = set.failed ? std::string(" [") + TR("Failed") + "]" : std::string();
                const std::string label = settings_.show_start_date_time
                                              ? std::format("{} - {} - {}{}###run{}", StartTimeText(set.system_time), set.Name(), duration, failed, set.ui_id)
                                              : std::format("{} - {}{}###run{}", set.Name(), duration, failed, set.ui_id);
                if (set.collapse_once) {
                    ImGui::SetNextItemOpen(false);
                    set.collapse_once = false;
                }
                else {
                    ImGui::SetNextItemOpen(true, ImGuiCond_Once);
                }
                bool open = true;
                if (ImGui::CollapsingHeader(label.c_str(), &open)) {
                    ImGui::PushID(static_cast<int>(set.ui_id));
                    DrawObjectives(set);
                    ImGui::PopID();
                }
                if (!open) to_delete = it->first;
            }
            if (to_delete) {
                if (current_ == runs_[*to_delete].get()) current_ = nullptr;
                runs_.erase(*to_delete);
                runs_dirty_ = true;
            }
        }
        ImGui::End();
        if (!window_open) {
            settings_.show_splits_window = false;
            RequestSave();
        }
    }

    void DrawCurrentRunWindow()
    {
        const float s = sdk::Scale();
        ImGui::SetNextWindowSize(ImVec2(320 * s, 0), ImGuiCond_FirstUseEver);
        const auto title = std::format("{} - {}###ObjectiveTimerCurrentRun", current_->Name(), FormatTime(current_->Duration(), settings_.show_decimal));
        bool open = true;
        if (ImGui::Begin(title.c_str(), &open)) DrawObjectives(*current_);
        ImGui::End();
        if (!open) {
            settings_.show_current_run_window = false;
            RequestSave();
        }
    }

    GW::HookEntry stoc_hook_;
    GW::HookEntry ui_hook_;
    std::map<uint32_t, std::unique_ptr<ObjectiveSet>> runs_;
    ObjectiveSet* current_ = nullptr;
    unsigned next_ui_id_ = 0;
    bool runs_loaded_ = false;
    bool runs_dirty_ = false;
    bool in_dungeon_ = false;
    bool load_pending_ = false;
    uint32_t leaving_map_ = 0;
    std::optional<GW::Packet::StoC::InstanceLoadInfo> load_info_;
    std::optional<GW::Packet::StoC::InstanceLoadFile> load_file_;
    std::optional<GW::Packet::StoC::InstanceTimer> load_timer_;
    uint32_t cave_start_ = 0;  // instance time of the DoA cave trigger
    std::optional<std::chrono::steady_clock::time_point> deep_start_;
};
}

sdk::IModule* CreateInstanceTimer()
{
    return new InstanceTimerModule();
}

}
