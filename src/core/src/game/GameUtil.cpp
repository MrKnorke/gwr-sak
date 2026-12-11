#include "GameUtil.h"

#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameEntities/Party.h>
#include <GWCA/GameEntities/Player.h>
#include <GWCA/Managers/ChatMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/PlayerMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <mutex>

namespace gwr::core::game_util {

namespace {
struct QueuedChat {
    char channel = 0;
    std::wstring message;
};
std::mutex g_chat_mutex;
std::deque<QueuedChat> g_chat;
std::chrono::steady_clock::time_point g_next_chat{};
constexpr auto kChatGap = std::chrono::milliseconds(700);
}

std::vector<uint32_t> PartyAgentIds(bool allies)
{
    std::vector<uint32_t> ids;
    const GW::PartyInfo* info = GW::PartyMgr::GetPartyInfo();
    if (!info) return ids;
    auto add = [&](uint32_t id) {
        if (id && std::ranges::find(ids, id) == ids.end()) ids.push_back(id);
    };
    for (const auto& player : info->players) {
        if (const auto* p = GW::PlayerMgr::GetPlayerByID(player.login_number)) add(p->agent_id);
        if (info->heroes.valid()) {
            for (const auto& hero : info->heroes) {
                if (hero.owner_player_id == player.login_number) add(hero.agent_id);
            }
        }
    }
    if (info->henchmen.valid()) {
        for (const auto& hench : info->henchmen) add(hench.agent_id);
    }
    if (!allies) return ids;
    // Pets (own and heroes') are not in PartyInfo::others; the world context lists them.
    if (const auto* world = GW::GetWorldContext(); world && world->pets.valid()) {
        for (const auto& pet : world->pets) add(pet.agent_id);
    }
    if (info->others.valid()) {
        for (const auto id : info->others) add(id);
    }
    return ids;
}

void QueueChat(char channel, std::wstring message)
{
    if (message.empty()) return;
    std::scoped_lock lock(g_chat_mutex);
    g_chat.push_back({channel, std::move(message)});
}

void Tick()
{
    QueuedChat next;
    {
        std::scoped_lock lock(g_chat_mutex);
        if (g_chat.empty()) return;
        if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading) {
            g_chat.clear();
            return;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now < g_next_chat) return;
        next = std::move(g_chat.front());
        g_chat.pop_front();
        g_next_chat = now + kChatGap;
    }
    // Sent without the lock: a slash command runs its handler right here, and handlers
    // such as /ping queue chat themselves.
    if (!GW::Chat::SendChat(next.channel, next.message.c_str())) {
        sdk::Log(sdk::LogLevel::Warn, "chat", "could not send {}{}", next.channel, text::Narrow(next.message));
    }
}

float Distance(float ax, float ay, float bx, float by)
{
    return std::sqrt((ax - bx) * (ax - bx) + (ay - by) * (ay - by));
}

int SkillSlot(uint32_t skill_id)
{
    return GW::SkillbarMgr::GetSkillSlot(static_cast<GW::Constants::SkillID>(skill_id));
}

}
