#include "DamageLineLogic.h"

#include <algorithm>
#include <format>

namespace gwr::damage_line {

namespace {

// "heal <total> (direct <d> / regen <r> / prevented <p>)": prevented only when it counts as healing.
std::string Heal(const Values& v, const Options& o)
{
    const uint64_t prevented = o.prevented_in_healing ? v.prevented : 0;
    std::string t = "heal " + std::to_string(v.healing + prevented);
    if (!o.split || (!v.regen && !prevented)) return t;
    const uint64_t regen = std::min(v.regen, v.healing);
    t += std::format(" (direct {}", v.healing - regen);
    if (regen) t += std::format(" / regen {}", regen);
    if (prevented) t += std::format(" / prevented {}", prevented);
    return t + ")";
}

// The parts after the first one, as far as they apply to `v`.
void Tail(std::vector<std::string>& parts, const Values& v, const Options& o)
{
    if (v.healing || (o.prevented_in_healing && v.prevented)) parts.push_back(Heal(v, o));
    // Already part of the healing breakdown when it counts as healing.
    if (o.prevented && v.prevented && !(o.split && o.prevented_in_healing)) parts.push_back(std::format("prevented {}", v.prevented));
}

// Joins the parts with " ~ "; a part that no longer fits starts a new line with `prefix`.
std::vector<std::string> Pack(const std::vector<std::string>& parts, const std::string& prefix, size_t max_len)
{
    std::vector<std::string> lines;
    for (const auto& p : parts) {
        if (lines.empty()) lines.push_back(p);
        else if (lines.back().size() + 3 + p.size() <= max_len) lines.back() += " ~ " + p;
        else lines.push_back(prefix + p);
    }
    return lines;
}

}

std::string Split(uint64_t total, uint64_t part, const char* label)
{
    part = std::min(part, total);
    if (!part) return std::to_string(total);
    return std::format("{} (direct {} / {} {})", total, total - part, label, part);
}

std::vector<std::string> Member(int rank, double percent, const std::string& prof, const std::string& name, const Values& v,
                                float combat_s, const Options& o, size_t max_len)
{
    std::vector<std::string> parts;
    std::string head = std::format("#{:2} ~ {:4.1f}% ~ {} {} {}", rank, percent, prof, name,
                                   o.split ? Split(v.damage, v.degen, "degen") : std::to_string(v.damage));
    if (v.extra) head += std::format(" (+{} companions)", v.extra);
    parts.push_back(std::move(head));
    if (o.dps && combat_s > 0) parts.push_back(std::format("{:.0f}/s", v.damage / combat_s));
    Tail(parts, v, o);
    if (o.condi && v.condi_removed) parts.push_back(std::format("condi {}", v.condi_removed));
    if (o.hex && v.hex_removed) parts.push_back(std::format("hex {}", v.hex_removed));
    return Pack(parts, std::format("#{:2} ~ ", rank), max_len);
}

std::vector<std::string> Total(const Values& v, float combat_s, const Options& o, size_t max_len)
{
    std::vector<std::string> parts;
    parts.push_back("Total ~ " + (o.split ? Split(v.damage, v.degen, "degen") : std::to_string(v.damage)));
    if (combat_s > 0) parts.push_back(std::format("{:.0f}/s", v.damage / combat_s));
    Tail(parts, v, o);
    return Pack(parts, "Total ~ ", max_len);
}

}
