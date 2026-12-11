#include "GameText.h"

#include <gwr/TextUtil.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/GameContext.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Map.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>
#include <GWCA/Managers/UIMgr.h>

#include <atomic>
#include <cctype>
#include <map>
#include <memory>

namespace gwr::core::game_text {

namespace {

struct Entry {
    std::wstring encoded;
    std::string text;    // markup stripped
    std::string markup;  // as decoded, with <c=...> colour tags and line breaks
    bool started = false;
};

// Entries are never freed while the dll is loaded: the game may call back late.
std::map<std::pair<std::wstring, int>, std::unique_ptr<Entry>> g_cache;
std::atomic<int> g_pending{0};
const std::string kEmpty;

std::string StripMarkup(std::wstring_view s)
{
    std::wstring out;
    out.reserve(s.size());
    bool in_tag = false;
    for (const wchar_t c : s) {
        if (c == L'<') in_tag = true;
        else if (c == L'>') in_tag = false;
        else if (!in_tag) out += c;
    }
    return text::Narrow(out);
}

void __cdecl OnDecoded(void* param, const wchar_t* decoded)
{
    auto* entry = static_cast<Entry*>(param);
    entry->text = decoded ? StripMarkup(decoded) : std::string{};
    entry->markup = decoded ? text::Narrow(decoded) : std::string{};
    if (entry->text.empty()) entry->text = " ";
    if (entry->markup.empty()) entry->markup = " ";
    --g_pending;
}

Entry* Lookup(std::wstring_view encoded, int language)
{
    if (encoded.empty()) return nullptr;
    auto& slot = g_cache[{std::wstring(encoded), language}];
    if (!slot) slot = std::make_unique<Entry>();
    Entry& e = *slot;
    if (!e.started) {
        // No game context (character select, early startup): GW's text parser does not exist yet
        // and AsyncDecodeStr would dereference it. Leave the entry unstarted and retry later.
        const auto* game = GW::GetGameContext();
        if (!game || !game->text_parser) return &e;
        e.started = true;
        e.encoded = std::wstring(encoded);
        ++g_pending;
        const auto lang = language < 0 ? static_cast<GW::Constants::Language>(0xff) : static_cast<GW::Constants::Language>(language);
        GW::UI::AsyncDecodeStr(e.encoded.c_str(), OnDecoded, &e, lang);
    }
    return &e;
}

}

const std::string& Decode(std::wstring_view encoded, int language)
{
    const Entry* e = Lookup(encoded, language);
    return e ? e->text : kEmpty;
}

const std::string& DecodeMarkup(std::wstring_view encoded, int language)
{
    const Entry* e = Lookup(encoded, language);
    return e ? e->markup : kEmpty;
}

const std::string& DecodeId(uint32_t string_id, int language)
{
    wchar_t buffer[16]{};
    if (!string_id || !GW::UI::UInt32ToEncStr(string_id, buffer, 16)) return kEmpty;
    return Decode(buffer, language);
}

const std::string& SkillName(uint32_t skill_id, int language)
{
    const auto* skill = GW::SkillbarMgr::GetSkillConstantData(static_cast<GW::Constants::SkillID>(skill_id));
    return skill ? DecodeId(skill->name, language) : kEmpty;
}

const std::string& MapName(uint32_t map_id, int language)
{
    const auto* info = GW::Map::GetMapInfo(static_cast<GW::Constants::MapID>(map_id));
    return info ? DecodeId(info->name_id, language) : kEmpty;
}

const std::string& AgentName(uint32_t agent_id, int language)
{
    const wchar_t* enc = GW::Agents::GetAgentEncName(agent_id);
    return enc ? Decode(enc, language) : kEmpty;
}

std::string SkillAbbreviation(uint32_t skill_id)
{
    const auto& name = SkillName(skill_id);
    std::string out;
    bool word_start = true;
    for (const char c : name) {
        const auto uc = static_cast<unsigned char>(c);
        if (std::isspace(uc) || c == '-' || c == '\'' || c == '"' || c == '(') {
            word_start = c != '\'';
            continue;
        }
        if (word_start && std::isalnum(uc)) {
            out += static_cast<char>(std::toupper(uc));
            if (out.size() == 3) break;
        }
        word_start = false;
    }
    return out.empty() ? std::to_string(skill_id) : out;
}

int Pending()
{
    return g_pending.load();
}

}
