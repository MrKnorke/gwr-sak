#include "BuildLoader.h"
#include "HeroNicknames.h"
#include "GameText.h"
#include <map>
#include <string>

#include <gwr/sdk/ModuleBase.h>
#include <gwr/TextUtil.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Hero.h>
#include <GWCA/GameEntities/Party.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/PlayerMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>

#include "../modules/BuildLibraryLogic.h"
#include "../modules/RandomizeLogic.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <deque>
#include <mutex>
#include <gwr/I18n.h>

namespace gwr::core::build_loader {

namespace {

using Clock = std::chrono::steady_clock;

struct Pending {
    Request request;
    bool hero_added = false;
    Clock::time_point started{};
};

std::mutex g_mutex;
std::deque<Pending> g_queue;
Clock::time_point g_wait_until{};
int g_pending_mode = 0;

const GW::HeroPartyMember* FindMyHero(uint32_t hero_id)
{
    const GW::PartyInfo* party = GW::PartyMgr::GetPartyInfo();
    const GW::AgentLiving* me = GW::Agents::GetControlledCharacter();
    if (!party || !me || !party->heroes.valid()) return nullptr;
    for (const auto& h : party->heroes) {
        if (h.owner_player_id == me->login_number && static_cast<uint32_t>(h.hero_id) == hero_id) return &h;
    }
    return nullptr;
}

// Real attributes are 0..44; ids above (title tracks such as 51-53 that older captures of the
// skillbar included) make the game refuse the whole template. Rewrites such a code without them.
std::string Sanitize(const std::string& code)
{
    constexpr int kAttributeEnd = 45;
    const auto t = build_library::ParseTemplate(code);
    if (!t) return code;
    const bool bad = std::ranges::any_of(t->attributes, [](const auto& a) { return a.first >= kAttributeEnd; });
    if (!bad) return code;
    randomize::Build b;
    b.primary = t->primary;
    b.secondary = t->secondary;
    b.skills = t->skills;
    for (const auto& a : t->attributes) {
        if (a.first < kAttributeEnd) b.attributes.push_back(a);
    }
    return randomize::TemplateCode(b);
}

// Returns true when the request is finished (done or given up).
bool Process(Pending& p)
{
    const auto& r = p.request;
    if (r.hero_id == 0) {
        if (r.code.empty()) return true;
        if (!GW::SkillbarMgr::LoadSkillTemplate(Sanitize(r.code).c_str())) sdk::Toast(sdk::LogLevel::Warn, TR("Could not load build ") + r.code);
        return true;
    }
    if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Outpost) return true;
    if (!p.hero_added) {
        if (!FindMyHero(r.hero_id) && !GW::PartyMgr::AddHero(static_cast<GW::Constants::HeroID>(r.hero_id))) {
            sdk::Toast(sdk::LogLevel::Warn, std::string(TR("Could not add ")) + HeroName(r.hero_id));
            return true;
        }
        p.hero_added = true;
        p.started = Clock::now();
        return false;
    }
    const auto* hero = FindMyHero(r.hero_id);
    if (!hero) return Clock::now() - p.started > std::chrono::milliseconds(1500);
    if (!r.code.empty()) GW::SkillbarMgr::LoadSkillTemplate(hero->agent_id, Sanitize(r.code).c_str());
    if (r.behavior >= 0 && r.behavior <= 2) GW::PartyMgr::SetHeroBehavior(hero->agent_id, static_cast<GW::HeroBehavior>(r.behavior));
    if (!r.nickname.empty()) hero_nicknames::Set(r.hero_id, r.nickname);
    return true;
}

}

void LoadPlayer(const std::string& code)
{
    std::scoped_lock lock(g_mutex);
    g_queue.push_back({Request{0, code, 0}});
}

void LoadTeam(const std::vector<Request>& requests, bool kick_all_first, int mode)
{
    std::scoped_lock lock(g_mutex);
    g_queue.clear();
    if (kick_all_first && GW::Map::GetInstanceType() == GW::Constants::InstanceType::Outpost) {
        GW::PartyMgr::KickAllHeroes();
        g_wait_until = Clock::now() + std::chrono::milliseconds(500);
    }
    g_pending_mode = mode;
    for (const auto& r : requests) g_queue.push_back({r});
}

void Tick()
{
    std::scoped_lock lock(g_mutex);
    if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading) {
        g_queue.clear();
        return;
    }
    if (Clock::now() < g_wait_until) return;
    if (g_pending_mode && GW::Map::GetInstanceType() == GW::Constants::InstanceType::Outpost) {
        GW::PartyMgr::SetHardMode(g_pending_mode == 2);
        g_pending_mode = 0;
    }
    if (g_queue.empty()) return;
    if (Process(g_queue.front())) {
        g_queue.pop_front();
        g_wait_until = Clock::now() + std::chrono::milliseconds(80);
    }
}

const char* HeroName(uint32_t hero_id)
{
    static constexpr std::array names = {
        "Player",          "Norgu",       "Goren",          "Tahlkora",       "Master of Whispers", "Acolyte Jin", "Koss",
        "Dunkoro",         "Acolyte Sousuke", "Melonni",    "Zhed Shadowhoof", "General Morgahn",   "Margrid the Sly", "Zenmai",
        "Olias",           "Razah",       "M.O.X.",         "Keiran Thackeray", "Jora",             "Pyre Fierceshot", "Anton",
        "Livia",           "Hayda",       "Kahmu",          "Gwen",           "Xandra",             "Vekk",        "Ogden",
        "Mercenary 1",     "Mercenary 2", "Mercenary 3",    "Mercenary 4",    "Mercenary 5",        "Mercenary 6", "Mercenary 7",
        "Mercenary 8",     "Miku",        "Zei Ri",         "Devona",         "Ghost of Althea"};
    if (hero_id >= names.size()) return "?";
    // Mercenaries carry the name of their character: take it from the party agent while the
    // mercenary is in the party and remember it afterwards.
    if (hero_id >= 28 && hero_id <= 35) {
        static std::map<uint32_t, std::string> cache;
        if (const GW::PartyInfo* party = GW::PartyMgr::GetPartyInfo()) {
            const uint32_t me = static_cast<uint32_t>(GW::PlayerMgr::GetPlayerNumber());
            for (const auto& h : party->heroes) {
                if (h.owner_player_id != me || static_cast<uint32_t>(h.hero_id) != hero_id) continue;
                const std::string& n = game_text::AgentName(h.agent_id);
                if (!n.empty()) {
                    auto& slot = cache[hero_id];
                    if (slot != n) slot = n;
                    hero_nicknames::SetSeenName(hero_id, n);
                }
                break;
            }
        }
        // Not in the party: the account's hero list carries each mercenary's character name too
        // (HeroInfo::name), so the name is known without ever adding the mercenary.
        if (const auto* world = GW::GetWorldContext(); world && world->hero_info.valid()) {
            for (const auto& h : world->hero_info) {
                if (static_cast<uint32_t>(h.hero_id) != hero_id) continue;
                std::wstring w;
                bool plain = true;
                for (const wchar_t c : h.name) {
                    if (!c) break;
                    if (c < 0x20 || c > 0x17F) {  // encoded game text, not a plain name
                        plain = false;
                        break;
                    }
                    w.push_back(c);
                }
                if (plain && !w.empty()) {
                    std::string n = text::Narrow(w);
                    auto& slot = cache[hero_id];
                    if (slot != n) slot = n;
                    hero_nicknames::SetSeenName(hero_id, n);
                }
                break;
            }
        }
        if (const auto it = cache.find(hero_id); it != cache.end()) return it->second.c_str();
        // Not in the party this session: use the name saved from an earlier one.
        if (std::string saved = hero_nicknames::SeenName(hero_id); !saved.empty()) return (cache[hero_id] = std::move(saved)).c_str();
    }
    return names[hero_id];
}

std::vector<uint32_t> SelectableHeroes()
{
    std::vector<uint32_t> ids;
    for (uint32_t i = 0; i < static_cast<uint32_t>(GW::Constants::HeroID::Count); ++i) ids.push_back(i);
    return ids;
}

bool ParseChatBuild(const std::string& input, std::string* name, std::string* code)
{
    std::string text = input;
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.erase(text.begin());
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.pop_back();
    if (text.size() >= 2 && text.front() == '[' && text.back() == ']') text = text.substr(1, text.size() - 2);
    if (text.empty()) return false;
    const auto semi = text.rfind(';');
    if (semi == std::string::npos) {
        *name = {};
        *code = text;
    }
    else {
        *name = text.substr(0, semi);
        *code = text.substr(semi + 1);
    }
    return !code->empty() && code->find(' ') == std::string::npos;
}

}
