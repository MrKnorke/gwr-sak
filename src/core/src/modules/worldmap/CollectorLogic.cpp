#include "CollectorLogic.h"

#include <iterator>
#include <string>
#include <unordered_map>

namespace gwr::collectors {

namespace {

constexpr uint32_t Rgba(uint32_t r, uint32_t g, uint32_t b, uint32_t a = 255)
{
    return (a << 24) | (b << 16) | (g << 8) | r;
}

const std::unordered_multimap<std::string_view, const Collector*>& ByName()
{
    static const auto index = [] {
        std::unordered_multimap<std::string_view, const Collector*> m;
        for (const auto& c : world_map_data::kCollectors) m.emplace(GameName(c.name), &c);
        return m;
    }();
    return index;
}

std::string List(std::string_view semicolons)
{
    std::string out;
    for (const char ch : semicolons) out += ch == ';' ? std::string(", ") : std::string(1, ch);
    return out;
}

}

std::string_view GameName(std::string_view wiki_name)
{
    if (const auto p = wiki_name.find(" ("); p != std::string_view::npos && wiki_name.ends_with(')')) return wiki_name.substr(0, p);
    return wiki_name;
}

const Collector* Find(std::string_view english_name, uint32_t map_id)
{
    if (english_name.empty()) return nullptr;
    const auto [first, last] = ByName().equal_range(english_name);
    const Collector* any = nullptr;
    for (auto it = first; it != last; ++it) {
        if (static_cast<uint32_t>(it->second->map) == map_id) return it->second;
        if (!any) any = it->second;
    }
    return any;
}

bool Shown(const Collector& c, bool general, bool armor)
{
    return (general && (c.kinds & world_map_data::kGeneralCollector)) || (armor && (c.kinds & world_map_data::kArmorCollector));
}

const char* KindName(const Collector& c)
{
    const bool general = c.kinds & world_map_data::kGeneralCollector;
    const bool armor = c.kinds & world_map_data::kArmorCollector;
    if (general && armor) return "Collector and armor collector";
    return armor ? "Armor collector" : "Collector";
}

uint32_t KindColor(const Collector& c)
{
    return (c.kinds & world_map_data::kArmorCollector) ? Rgba(150, 190, 235) : Rgba(215, 165, 95);
}

namespace {

// One English plural word made singular, for trophy names.
std::string SingularWord(std::string_view w)
{
    // Names that are the same in both or irregular.
    static constexpr std::string_view kSame[] = {"Supplies", "Provisions", "Remains", "Flesh", "Moss", "Fur", "Dust", "Ooze"};
    for (const auto same : kSame) {
        if (w == same) return std::string(w);
    }
    if (w == "Teeth") return "Tooth";
    if (w.ends_with("ies") && w.size() > 4) return std::string(w.substr(0, w.size() - 3)) + "y";
    if (w.ends_with("xes") || w.ends_with("ches") || w.ends_with("shes")) return std::string(w.substr(0, w.size() - 2));
    if (w.ends_with("s") && !w.ends_with("ss")) return std::string(w.substr(0, w.size() - 1));
    return std::string(w);
}

}

std::string CollectedItem(std::string_view collects)
{
    while (!collects.empty() && collects.front() == ' ') collects.remove_prefix(1);
    size_t digits = 0;
    while (digits < collects.size() && collects[digits] >= '0' && collects[digits] <= '9') ++digits;
    const bool one = collects.substr(0, digits) == "1";
    std::string_view name = collects.substr(digits);
    while (!name.empty() && name.front() == ' ') name.remove_prefix(1);
    while (!name.empty() && name.back() == ' ') name.remove_suffix(1);
    if (one || digits == 0 || name.empty()) return std::string(name);
    // "Patches of Simian Fur": the word before "of" is the counted one.
    if (const auto of = name.find(" of "); of != std::string_view::npos) {
        const auto space = name.rfind(' ', of - 1);
        const size_t start = space == std::string_view::npos ? 0 : space + 1;
        return std::string(name.substr(0, start)) + SingularWord(name.substr(start, of - start)) + std::string(name.substr(of));
    }
    const auto space = name.rfind(' ');
    const size_t start = space == std::string_view::npos ? 0 : space + 1;
    return std::string(name.substr(0, start)) + SingularWord(name.substr(start));
}

std::string Describe(const Collector& c)
{
    std::string out;
    if (*c.collects) out += std::string("Collects: ") + c.collects;
    if (*c.rewards) out += std::string(out.empty() ? "" : "\n") + "Offers: " + List(c.rewards);
    if (*c.armor) out += std::string(out.empty() ? "" : "\n") + "Armor: " + List(c.armor);
    return out;
}

}
