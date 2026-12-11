#include "AoeEffects.h"

#include <GWCA/Constants/Constants.h>
#include <GWCA/GameContainers/GamePos.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/StoCMgr.h>
#include <GWCA/Packets/StoC.h>

#include <Windows.h>

#include <map>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace gwr::core::aoe_effects {

namespace {

namespace Range = GW::Constants::Range;
namespace SqrRange = GW::Constants::SqrRange;

enum SkillEffect : uint32_t {
    Chaos_storm = 131,
    Meteor_Shower = 341,
    Savannah_heat = 346,
    Lava_font = 347,
    Lava_font_overcast = 348,  // larger radius while overcast, distinct effect id
    Fire_Storm = 350,
    Breath_of_fire = 351,
    Maelstrom = 381,
    Barbed_Trap = 772,
    Barbed_Trap_Activate = 773,
    Flame_Trap = 774,
    Flame_Trap_Activate = 775,
    Spike_Trap = 777,
    Spike_Trap_Activate = 778,
    Bed_of_coals = 875,
    Churning_earth = 994,
};

struct EffectSettings {
    float range;
    uint32_t stoc_header;  // 0 = any packet
    uint32_t duration_ms;
};

// A trap going off: the placed trap's ring grows and expires shortly after.
struct EffectTrigger {
    uint32_t triggered_effect_id;
    uint32_t duration_ms;
    float range;
};

const std::unordered_map<uint32_t, EffectSettings>& Settings()
{
    static const std::unordered_map<uint32_t, EffectSettings> settings = [] {
        const uint32_t generic_value = GW::Packet::StoC::GenericValue::STATIC_HEADER;
        return std::unordered_map<uint32_t, EffectSettings>{
            {Maelstrom, {Range::Adjacent, 0, 10000}},
            {Chaos_storm, {Range::Adjacent, 0, 10000}},
            {Savannah_heat, {Range::Adjacent, 0, 5000}},
            {Breath_of_fire, {Range::Adjacent, 0, 5000}},
            {Lava_font, {Range::Adjacent, 0, 5000}},
            {Lava_font_overcast, {Range::Nearby, 0, 5000}},
            {Churning_earth, {Range::Nearby, 0, 5000}},
            // One PlayEffect per wave; short duration plus the wave dedup below keeps one ring.
            {Meteor_Shower, {Range::Adjacent, 0, 4000}},
            {Fire_Storm, {Range::Adjacent, 0, 4000}},
            {Bed_of_coals, {Range::Adjacent, 0, 5000}},
            {Barbed_Trap, {Range::Adjacent, generic_value, 90000}},
            {Flame_Trap, {Range::Adjacent, generic_value, 90000}},
            {Spike_Trap, {Range::Adjacent, generic_value, 90000}},
        };
    }();
    return settings;
}

const std::unordered_map<uint32_t, EffectTrigger> kTriggers = {
    {Barbed_Trap_Activate, {Barbed_Trap, 2000, Range::Nearby}},
    {Flame_Trap_Activate, {Flame_Trap, 2000, Range::Nearby}},
    {Spike_Trap_Activate, {Spike_Trap, 2000, Range::Nearby}},
};

// A recent skill activation, so a caster-less ground effect (Fire Storm, Meteor Shower) can be
// attributed to enemy/ally by where it lands.
struct PendingCast {
    GW::Vec2f pos;
    bool from_enemy;
    uint64_t time;
};
constexpr size_t kMaxPendingCasts = 32;
constexpr uint64_t kPendingCastTtl = 8000;

std::mutex g_mutex;
std::vector<ActiveEffect> g_effects;
std::vector<PendingCast> g_pending_casts;
std::map<std::pair<float, float>, uint64_t> g_triggers_handled;
uint64_t g_next_uid = 1;
int g_refs = 0;
GW::HookEntry g_hook;

uint64_t Now()
{
    return GetTickCount64();
}

bool InExplorable()
{
    return GW::Map::GetInstanceType() == GW::Constants::InstanceType::Explorable;
}

const GW::AgentLiving* Living(uint32_t agent_id)
{
    const GW::Agent* a = GW::Agents::GetAgentByID(agent_id);
    return a ? a->GetAsAgentLiving() : nullptr;
}

// 1 = enemy, 0 = our side (player, party, heroes, henchmen), -1 = ignore.
int SourceOf(const GW::AgentLiving* caster)
{
    if (!caster) return -1;
    if (caster->allegiance == GW::Constants::Allegiance::Enemy) return 1;
    if (caster->allegiance == GW::Constants::Allegiance::Ally_NonAttackable) return 0;
    return -1;
}

void AddEffect(uint32_t effect_id, float x, float y, uint32_t zplane, bool from_enemy, const EffectSettings& settings)
{
    const GW::Vec2f pos(x, y);
    const auto close_by = [&pos](const ActiveEffect& e) { return GW::GetSquareDistance(pos, GW::Vec2f(e.x, e.y)) < SqrRange::Adjacent; };
    // Overcast Lava Font fires alongside the normal one; keep only the larger ring.
    if (effect_id == Lava_font) {
        for (const auto& e : g_effects)
            if (e.effect_id == Lava_font_overcast && close_by(e)) return;
    }
    else if (effect_id == Lava_font_overcast) {
        std::erase_if(g_effects, [&](const ActiveEffect& e) { return e.effect_id == Lava_font && close_by(e); });
    }
    // Repeated waves at the same spot refresh the ring instead of stacking copies.
    for (auto& e : g_effects) {
        if (e.effect_id == effect_id && close_by(e)) {
            e.start_ms = Now();
            return;
        }
    }
    g_effects.push_back({g_next_uid++, effect_id, x, y, zplane, Now(), settings.duration_ms, settings.range, from_enemy});
}

void RecordPendingCast(uint32_t caster_id, uint32_t location_id)
{
    const int src = SourceOf(Living(caster_id));
    if (src < 0) return;
    const GW::Agent* loc = GW::Agents::GetAgentByID(location_id ? location_id : caster_id);
    if (!loc) return;
    const auto now = Now();
    std::erase_if(g_pending_casts, [now](const PendingCast& p) { return now - p.time > kPendingCastTtl; });
    g_pending_casts.push_back({{loc->pos.x, loc->pos.y}, src == 1, now});
    if (g_pending_casts.size() > kMaxPendingCasts) g_pending_casts.erase(g_pending_casts.begin());
}

int MatchPendingCast(const GW::Vec2f& pos)
{
    int best = -1;
    float best_d = SqrRange::Area;
    const auto now = Now();
    for (const auto& pc : g_pending_casts) {
        if (now - pc.time > kPendingCastTtl) continue;
        const float d = GW::GetSquareDistance(pos, pc.pos);
        if (d <= best_d) {
            best_d = d;
            best = pc.from_enemy ? 1 : 0;
        }
    }
    return best;
}

void HandleTrigger(uint32_t effect_id, const GW::Vec2f& pos)
{
    const auto it = kTriggers.find(effect_id);
    if (it == kTriggers.end()) return;
    const auto& trigger = it->second;
    const auto now = Now();
    std::erase_if(g_triggers_handled, [now](const auto& entry) { return now - entry.second > 5000; });
    // Spike Trap triggers three times over two seconds; only the first counts.
    if (!g_triggers_handled.emplace(std::pair{pos.x, pos.y}, now).second) return;
    ActiveEffect* closest = nullptr;
    float closest_d = SqrRange::Nearby;
    for (auto& e : g_effects) {
        if (e.effect_id != trigger.triggered_effect_id) continue;
        const float d = GW::GetSquareDistance(pos, GW::Vec2f(e.x, e.y));
        if (d > closest_d) continue;
        closest = &e;
        closest_d = d;
    }
    if (closest) {
        closest->start_ms = now;
        closest->duration_ms = trigger.duration_ms;
        closest->range = trigger.range;
    }
}

const EffectSettings* Find(uint32_t effect_id, uint32_t header)
{
    const auto it = Settings().find(effect_id);
    if (it == Settings().end()) return nullptr;
    if (it->second.stoc_header && it->second.stoc_header != header) return nullptr;
    return &it->second;
}

void OnGenericValue(GW::HookStatus*, const GW::Packet::StoC::GenericValue* pak)
{
    if (!InExplorable()) return;
    std::scoped_lock lock(g_mutex);
    if (pak->value_id == GW::Packet::StoC::GenericValueID::skill_activated) {
        RecordPendingCast(pak->agent_id, 0);
        return;
    }
    if (pak->value_id != GW::Packet::StoC::GenericValueID::effect_on_agent) return;
    const auto* settings = Find(pak->value, pak->header);
    if (!settings) return;
    const auto* caster = Living(pak->agent_id);
    const int src = SourceOf(caster);
    if (src < 0) return;
    AddEffect(pak->value, caster->pos.x, caster->pos.y, caster->pos.zplane, src == 1, *settings);
}

void OnGenericValueTarget(GW::HookStatus*, const GW::Packet::StoC::GenericValueTarget* pak)
{
    if (!InExplorable()) return;
    std::scoped_lock lock(g_mutex);
    if (pak->Value_id == GW::Packet::StoC::GenericValueID::skill_activated) {
        RecordPendingCast(pak->target, pak->caster);  // fields are swapped in this variant
        return;
    }
    if (pak->Value_id != GW::Packet::StoC::GenericValueID::effect_on_target) return;
    const auto* settings = Find(pak->value, pak->header);
    if (!settings || pak->caster == pak->target) return;
    const int src = SourceOf(Living(pak->caster));
    if (src < 0) return;
    const GW::Agent* target = GW::Agents::GetAgentByID(pak->target);
    if (!target) return;
    AddEffect(pak->value, target->pos.x, target->pos.y, target->pos.zplane, src == 1, *settings);
}

void OnPlayEffect(GW::HookStatus*, const GW::Packet::StoC::PlayEffect* pak)
{
    if (!InExplorable()) return;
    std::scoped_lock lock(g_mutex);
    HandleTrigger(pak->effect_id, pak->coords);
    const auto* settings = Find(pak->effect_id, pak->header);
    if (!settings) return;
    int src = SourceOf(Living(pak->agent_id));
    if (src < 0) {
        // Fire Storm / Meteor Shower carry no caster; match the landing spot to a recent cast.
        // Unknown counts as enemy: better a false warning than a missing one.
        src = MatchPendingCast(pak->coords);
        if (src < 0) src = 1;
    }
    AddEffect(pak->effect_id, pak->coords.x, pak->coords.y, pak->plane, src == 1, *settings);
}

}  // namespace

void Initialize()
{
    if (g_refs++ > 0) return;
    constexpr int kAfterGame = 0x8000;
    GW::StoC::RegisterPacketCallback<GW::Packet::StoC::GenericValue>(&g_hook, OnGenericValue, kAfterGame);
    GW::StoC::RegisterPacketCallback<GW::Packet::StoC::GenericValueTarget>(&g_hook, OnGenericValueTarget, kAfterGame);
    GW::StoC::RegisterPacketCallback<GW::Packet::StoC::PlayEffect>(&g_hook, OnPlayEffect, kAfterGame);
    GW::StoC::RegisterPacketCallback<GW::Packet::StoC::GameSrvTransfer>(
        &g_hook, [](GW::HookStatus*, GW::Packet::StoC::GameSrvTransfer*) { Clear(); }, kAfterGame);
}

void Terminate()
{
    if (g_refs == 0 || --g_refs > 0) return;
    GW::StoC::RemoveCallbacks(&g_hook);
    Clear();
}

void GetActive(std::vector<ActiveEffect>& out)
{
    out.clear();
    std::scoped_lock lock(g_mutex);
    const auto now = Now();
    std::erase_if(g_effects, [now](const ActiveEffect& e) { return now - e.start_ms > e.duration_ms; });
    out = g_effects;
}

void Clear()
{
    std::scoped_lock lock(g_mutex);
    g_effects.clear();
    g_pending_casts.clear();
    g_triggers_handled.clear();
}

}
