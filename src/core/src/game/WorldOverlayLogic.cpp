#include "WorldOverlayLogic.h"

#include "TraderPricesData.h"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <numbers>
#include <unordered_map>

namespace gwr::world_overlay {

std::vector<RingSpec> SkillRings(const SkillArea& skill)
{
    std::vector<RingSpec> out;
    if (skill.shout_like) out.push_back({kEarshot, RingKind::Earshot, false});
    if (skill.ritual) out.push_back({kSpiritRange, RingKind::Effect, false});
    // Below 50 are spawn offsets (Shelter's 10), ~5000 means party-wide: neither is a ring.
    const float aoe = skill.stale_aoe ? skill.const_effect : skill.aoe_range;
    if (aoe > 50.f && aoe < 4990.f) out.push_back({aoe, RingKind::Aoe, skill.spell_like && skill.targets_other});
    if (!skill.stale_aoe && skill.const_effect > 50.f && skill.const_effect < 4990.f)
        out.push_back({skill.const_effect, RingKind::Effect, false});
    for (size_t i = 0; i < out.size(); ++i) {
        for (size_t j = out.size(); j-- > i + 1;) {
            if (std::fabs(out[i].radius - out[j].radius) < 15.f) out.erase(out.begin() + static_cast<std::ptrdiff_t>(j));
        }
    }
    std::erase_if(out, [](const RingSpec& s) { return s.radius > kMaxRingRadius; });
    return out;
}

float DangerEnvelope(float elapsed_ms, float duration_ms, float t_seconds, float pulse_hz)
{
    const float remaining = duration_ms - elapsed_ms;
    float env = std::clamp(elapsed_ms / 200.f, 0.f, 1.f) * std::clamp(remaining / 400.f, 0.f, 1.f);
    if (pulse_hz > 0.f) env *= 0.8f + 0.2f * std::sin(t_seconds * pulse_hz * 2.f * std::numbers::pi_v<float>);
    return env;
}

namespace {

std::string Lower(std::string_view s)
{
    std::string out(s);
    for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

}  // namespace

NamePattern::NamePattern(std::string_view text)
{
    const auto last = text.rfind('/');
    if (text.size() >= 2 && text.front() == '/' && last != 0) {
        const auto body = text.substr(1, last - 1);
        const auto flags = text.substr(last + 1);
        auto syntax = std::regex::ECMAScript;
        if (flags.find('I') == std::string_view::npos) syntax |= std::regex::icase;
        try {
            regex_.emplace(std::string(body), syntax);
            valid_ = !body.empty();
        }
        catch (const std::regex_error&) {
            regex_.reset();
            valid_ = false;
        }
        return;
    }
    needle_ = Lower(text);
    valid_ = !needle_.empty();
}

bool NamePattern::Matches(std::string_view name) const
{
    if (!valid_) return false;
    if (regex_) return std::regex_search(name.begin(), name.end(), *regex_);
    return Lower(name).find(needle_) != std::string::npos;
}

const char* TraderPriceId(uint32_t item_type, uint32_t model_id, std::span<const uint32_t> mods)
{
    static const std::unordered_map<uint32_t, const char*> by_mod = [] {
        std::unordered_map<uint32_t, const char*> m;
        for (const auto& e : trader_prices::kPriceEntries) m.emplace(e.mod, e.id);
        return m;
    }();
    constexpr uint32_t kMaterials = 11;  // GW::Constants::ItemType::Materials_Zcoins
    if (item_type == kMaterials) {
        const auto it = by_mod.find((item_type << 16) | (model_id & 0xFFFF));
        return it == by_mod.end() ? nullptr : it->second;
    }
    for (const uint32_t mod : mods) {
        const auto it = by_mod.find(mod);
        if (it != by_mod.end()) return it->second;
    }
    return nullptr;
}

// Named namespace: glaze cannot reflect types with internal linkage.
namespace quotes_json {

struct QuoteEntry {
    double p = 0;
};
struct QuotesResponse {
    std::map<std::string, QuoteEntry> sell;
};
struct QuoteTableResponse {
    std::map<std::string, QuoteEntry> buy;
    std::map<std::string, QuoteEntry> sell;
};

}

std::map<std::string, uint32_t, std::less<>> ParseTraderQuotes(std::string_view json)
{
    std::map<std::string, uint32_t, std::less<>> out;
    quotes_json::QuotesResponse parsed{};
    constexpr glz::opts opts{.error_on_unknown_keys = false};
    const std::string buffer(json);  // glaze reads null-terminated buffers by default
    if (glz::read<opts>(parsed, buffer)) return out;
    for (const auto& [id, entry] : parsed.sell) {
        if (entry.p > 0) out.emplace(id, static_cast<uint32_t>(entry.p));
    }
    return out;
}

TraderQuoteTable ParseTraderQuoteTable(std::string_view json)
{
    TraderQuoteTable out;
    quotes_json::QuoteTableResponse parsed{};
    constexpr glz::opts opts{.error_on_unknown_keys = false};
    const std::string buffer(json);
    if (glz::read<opts>(parsed, buffer)) return out;
    for (const auto& [id, entry] : parsed.buy) {
        if (entry.p > 0) out.buy.emplace(id, static_cast<uint32_t>(entry.p));
    }
    for (const auto& [id, entry] : parsed.sell) {
        if (entry.p > 0) out.sell.emplace(id, static_cast<uint32_t>(entry.p));
    }
    return out;
}

}
