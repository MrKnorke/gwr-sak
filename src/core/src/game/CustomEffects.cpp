#include "CustomEffects.h"

#include <GWCA/Constants/Constants.h>
#include <GWCA/GameContainers/Array.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/EffectMgr.h>
#include <GWCA/Managers/MemoryMgr.h>
#include <GWCA/Managers/UIMgr.h>

#include <cstring>

namespace gwr::core::custom_effects {

namespace {

constexpr uint32_t kIdMask = 0xff000000u;
constexpr uint32_t kIdBase = 0x0f000000u;

// Appends to an array owned by the game, growing it on the game's heap.
template <typename T>
T* AppendToGwArray(GW::BaseArray<T>& arr, const T& element)
{
    if (arr.m_size >= arr.m_capacity) {
        auto* buffer = static_cast<T*>(GW::MemoryMgr::MemRealloc(arr.m_buffer, (arr.m_size + 1) * sizeof(T)));
        if (!buffer) return nullptr;
        arr.m_buffer = buffer;
        arr.m_capacity = arr.m_size + 1;
    }
    std::memcpy(static_cast<void*>(&arr.m_buffer[arr.m_size]), &element, sizeof(T));
    return &arr.m_buffer[arr.m_size++];
}

// Removes by shifting the rest down; the capacity stays for the next append.
template <typename T>
void RemoveFromGwArray(GW::BaseArray<T>& arr, uint32_t index)
{
    if (index >= arr.m_size) return;
    if (const uint32_t rest = arr.m_size - index - 1)
        std::memmove(static_cast<void*>(&arr.m_buffer[index]), &arr.m_buffer[index + 1], rest * sizeof(T));
    --arr.m_size;
}

// The player's effect list; the game only creates it once the player has had an effect.
GW::EffectArray* PlayerEffectsOrCreate(uint32_t agent_id)
{
    if (auto* effects = GW::Effects::GetAgentEffects(agent_id)) return effects;
    auto* party = GW::Effects::GetPartyEffectsArray();
    if (!party) return nullptr;
    alignas(GW::AgentEffects) unsigned char raw[sizeof(GW::AgentEffects)] = {};
    auto* entry = reinterpret_cast<GW::AgentEffects*>(raw);
    entry->agent_id = agent_id;
    if (!AppendToGwArray(*party, *entry)) return nullptr;
    return GW::Effects::GetAgentEffects(agent_id);
}

}

uint32_t Add(GW::Constants::SkillID skill_id, float duration_seconds)
{
    const uint32_t agent_id = GW::Agents::GetControlledCharacterId();
    if (!agent_id) return 0;
    auto* effects = PlayerEffectsOrCreate(agent_id);
    if (!effects) return 0;

    const uint32_t id = EffectId(skill_id);
    Remove(id);

    GW::Effect effect{};
    effect.skill_id = skill_id;
    effect.effect_id = id;
    effect.duration = duration_seconds;
    effect.timestamp = GW::MemoryMgr::GetSkillTimer();

    GW::UI::UIPacket::kEffectAdd packet{};
    packet.agent_id = agent_id;
    packet.effect = AppendToGwArray(*effects, effect);
    if (!packet.effect) return 0;
    GW::UI::SendUIMessage(GW::UI::UIMessage::kEffectAdd, &packet);
    return id;
}

bool Remove(uint32_t effect_id)
{
    if ((effect_id & kIdMask) != kIdBase) return false;
    auto* effects = GW::Effects::GetAgentEffects(GW::Agents::GetControlledCharacterId());
    if (!effects || !effects->m_buffer) return false;
    for (uint32_t i = 0; i < effects->m_size; ++i) {
        if (effects->m_buffer[i].effect_id != effect_id) continue;
        RemoveFromGwArray(*effects, i);
        GW::UI::SendUIMessage(GW::UI::UIMessage::kEffectRemove, reinterpret_cast<void*>(static_cast<uintptr_t>(effect_id)));
        return true;
    }
    return false;
}

}
