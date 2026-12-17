#include "HeroNicknames.h"

#include <gwr/TextUtil.h>

#include <GWCA/GameEntities/Hero.h>
#include <GWCA/GameEntities/Party.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/PlayerMgr.h>
#include <GWCA/Managers/UIMgr.h>

#include <atomic>
#include <mutex>
#include <string>
#include <unordered_map>

namespace gwr::core::hero_nicknames {

namespace {

std::mutex g_mutex;
std::map<std::string, std::string> g_names;
std::map<std::string, std::string> g_seen;
std::atomic<uint32_t> g_version{1};

// The tag keeps pointing at these, so they must outlive the message.
std::unordered_map<uint32_t, std::wstring> g_encoded;
GW::HookEntry g_hook;
bool g_installed = false;

uint32_t HeroIdOfAgent(uint32_t agent_id)
{
    const GW::PartyInfo* party = GW::PartyMgr::GetPartyInfo();
    if (!party || !party->heroes.valid()) return 0;
    const uint32_t me = static_cast<uint32_t>(GW::PlayerMgr::GetPlayerNumber());
    for (const auto& h : party->heroes) {
        if (h.agent_id == agent_id && h.owner_player_id == me) return static_cast<uint32_t>(h.hero_id);
    }
    return 0;
}

void OnNameTag(GW::HookStatus*, GW::UI::UIMessage, void* wparam, void*)
{
    auto* info = static_cast<GW::UI::AgentNameTagInfo*>(wparam);
    if (!info || !info->name_enc) return;
    const uint32_t hero_id = HeroIdOfAgent(info->agent_id);
    if (!hero_id) return;
    const std::string nick = Get(hero_id);
    if (nick.empty()) return;
    // 0x108 0x107 <text> 0x1: the game's encoding for a literal string.
    std::wstring enc = L"\x108\x107" + text::Widen(nick) + L"\x1";
    std::scoped_lock lock(g_mutex);
    auto& slot = g_encoded[info->agent_id];
    if (slot != enc) slot = std::move(enc);
    info->name_enc = slot.data();
}

}

std::string Get(uint32_t hero_id)
{
    std::scoped_lock lock(g_mutex);
    const auto it = g_names.find(std::to_string(hero_id));
    return it == g_names.end() ? std::string() : it->second;
}

void Set(uint32_t hero_id, const std::string& nickname)
{
    std::scoped_lock lock(g_mutex);
    const auto key = std::to_string(hero_id);
    if (nickname.empty()) {
        if (g_names.erase(key) == 0) return;
    }
    else {
        auto& v = g_names[key];
        if (v == nickname) return;
        v = nickname;
    }
    ++g_version;
}

std::map<std::string, std::string> All()
{
    std::scoped_lock lock(g_mutex);
    return g_names;
}

void Replace(const std::map<std::string, std::string>& all)
{
    std::scoped_lock lock(g_mutex);
    if (g_names == all) return;
    g_names = all;
    ++g_version;
}

std::string SeenName(uint32_t hero_id)
{
    std::scoped_lock lock(g_mutex);
    const auto it = g_seen.find(std::to_string(hero_id));
    return it == g_seen.end() ? std::string() : it->second;
}

void SetSeenName(uint32_t hero_id, const std::string& name)
{
    if (name.empty()) return;
    std::scoped_lock lock(g_mutex);
    auto& v = g_seen[std::to_string(hero_id)];
    if (v == name) return;
    v = name;
    ++g_version;
}

std::map<std::string, std::string> AllSeen()
{
    std::scoped_lock lock(g_mutex);
    return g_seen;
}

void ReplaceSeen(const std::map<std::string, std::string>& all)
{
    std::scoped_lock lock(g_mutex);
    if (g_seen == all) return;
    g_seen = all;
    ++g_version;
}

uint32_t Version()
{
    return g_version;
}

void InstallHook()
{
    if (g_installed) return;
    g_installed = true;
    constexpr int kBeforeGame = -0x8000;
    GW::UI::RegisterUIMessageCallback(&g_hook, GW::UI::UIMessage::kShowAgentNameTag, OnNameTag, kBeforeGame);
    GW::UI::RegisterUIMessageCallback(&g_hook, GW::UI::UIMessage::kSetAgentNameTagAttribs, OnNameTag, kBeforeGame);
}

void RemoveHook()
{
    if (!g_installed) return;
    g_installed = false;
    GW::UI::RemoveUIMessageCallback(&g_hook);
}

}
