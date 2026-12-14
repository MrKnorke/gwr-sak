// Item collector (Pre-Searing): every item a character has ever had, with its rarity, the best value of every
// upgrade/stat line seen on it (percentages of runes, inscriptions and weapon mods) and the best weapon damage.
// Game-independent (tested in tests/ItemCollectorTests.cpp); the module reads the game's item descriptions.
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace gwr::item_collector {

enum Rarity { kWhite = 0, kBlue = 1, kPurple = 2, kGold = 3, kGreen = 4 };

// One stat line of an item description, e.g. "Damage +15% (while Enchanted)" -> label "Damage +#% (while Enchanted)", best 15.
struct Stat {
    std::string label;
    double best = 0;
    std::string text;  // the line with the best value, as shown in the game
};

struct Entry {
    std::string name;
    int rarity = kWhite;
    uint32_t type = 0;
    uint32_t model = 0;
    int seen = 0;      // distinct items of this kind picked up or seen in bags
    int best_max = 0;  // best weapon damage (max of the highest range seen), 0 = not a weapon
    int best_min = 0;
    int64_t first_seen = 0;
    std::vector<Stat> stats;
};

struct Upgrade {  // a stat line over all items: where the best value came from
    Stat stat;
    std::string item;
};

inline std::string Trim(std::string_view s)
{
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) s.remove_suffix(1);
    return std::string(s);
}

// The game's markup split into plain lines: <br> and newlines break, all other <tags> go.
inline std::vector<std::string> SplitLines(std::string_view markup)
{
    std::vector<std::string> out;
    std::string cur;
    for (size_t i = 0; i < markup.size();) {
        const char c = markup[i];
        if (c == '<') {
            const size_t end = markup.find('>', i);
            if (end == std::string_view::npos) break;
            const std::string_view tag = markup.substr(i + 1, end - i - 1);
            if (tag == "br" || tag == "br/" || tag == "br /") {
                if (const auto t = Trim(cur); !t.empty()) out.push_back(t);
                cur.clear();
            }
            i = end + 1;
        }
        else if (c == '\n') {
            if (const auto t = Trim(cur); !t.empty()) out.push_back(t);
            cur.clear();
            ++i;
        }
        else {
            cur += c;
            ++i;
        }
    }
    if (const auto t = Trim(cur); !t.empty()) out.push_back(t);
    return out;
}

inline bool IsDigit(char c)
{
    return c >= '0' && c <= '9';
}

// "Sword Damage: 15-22" (hyphen or en dash) -> 15 / 22. Lines like "Damage +15%" have no range and do not match.
inline bool ParseDamage(std::string_view line, int& min, int& max)
{
    if (line.find("Damage") == std::string_view::npos) return false;
    for (size_t i = 0; i < line.size(); ++i) {
        if (!IsDigit(line[i]) || (i > 0 && IsDigit(line[i - 1]))) continue;
        size_t j = i;
        int a = 0;
        while (j < line.size() && IsDigit(line[j])) a = a * 10 + (line[j++] - '0');
        while (j < line.size() && line[j] == ' ') ++j;
        if (j < line.size() && line[j] == '-') ++j;
        else if (line.substr(j, 3) == "\xE2\x80\x93") j += 3;
        else continue;
        while (j < line.size() && line[j] == ' ') ++j;
        if (j >= line.size() || !IsDigit(line[j])) continue;
        int b = 0;
        while (j < line.size() && IsDigit(line[j])) b = b * 10 + (line[j++] - '0');
        min = std::min(a, b);
        max = std::max(a, b);
        return true;
    }
    return false;
}

// A line worth tracking: a number with a percent sign or a plus/minus sign (upgrade effects), not the
// requirement, value or damage lines.
inline bool IsStatLine(std::string_view line)
{
    if (line.empty() || !std::ranges::any_of(line, IsDigit)) return false;
    if (line.starts_with("Requires") || line.find("Value") != std::string_view::npos) return false;
    int mn = 0, mx = 0;
    if (ParseDamage(line, mn, mx)) return false;
    if (line.find('%') != std::string_view::npos) return true;
    for (size_t i = 0; i + 1 < line.size(); ++i) {
        if ((line[i] == '+' || line[i] == '-') && IsDigit(line[i + 1]) && (i == 0 || line[i - 1] == ' ')) return true;
    }
    return false;
}

// Digits become '#'; first number is the value. Returns false when there is no number.
inline bool Label(std::string_view line, std::string& label, double& value)
{
    label.clear();
    bool found = false;
    value = 0;
    for (size_t i = 0; i < line.size();) {
        if (!IsDigit(line[i])) {
            label += line[i++];
            continue;
        }
        double v = 0;
        while (i < line.size() && IsDigit(line[i])) v = v * 10 + (line[i++] - '0');
        if (!found) value = v;
        found = true;
        label += '#';
    }
    return found;
}

// Merges one sighting into the entry; true when anything about it improved or is new.
inline bool Merge(Entry& e, const std::vector<std::string>& lines)
{
    bool changed = false;
    for (const auto& line : lines) {
        int mn = 0, mx = 0;
        if (ParseDamage(line, mn, mx)) {
            if (mx > e.best_max || (mx == e.best_max && mn > e.best_min)) {
                e.best_max = mx;
                e.best_min = mn;
                changed = true;
            }
            continue;
        }
        if (!IsStatLine(line)) continue;
        std::string label;
        double value = 0;
        if (!Label(line, label, value)) continue;
        auto it = std::ranges::find_if(e.stats, [&](const Stat& s) { return s.label == label; });
        if (it == e.stats.end()) {
            e.stats.push_back({label, value, line});
            changed = true;
        }
        else if (value > it->best) {
            it->best = value;
            it->text = line;
            changed = true;
        }
    }
    return changed;
}

inline std::string Key(uint32_t type, uint32_t model, int rarity)
{
    return std::to_string(type) + ':' + std::to_string(model) + ':' + std::to_string(rarity);
}

inline Entry* Find(std::vector<Entry>& entries, uint32_t type, uint32_t model, int rarity)
{
    for (auto& e : entries) {
        if (e.type == type && e.model == model && e.rarity == rarity) return &e;
    }
    return nullptr;
}

// Every stat line over all items with its best value and the item it was found on, best first within a label.
inline std::vector<Upgrade> Upgrades(const std::vector<Entry>& entries)
{
    std::vector<Upgrade> out;
    for (const auto& e : entries) {
        for (const auto& s : e.stats) {
            auto it = std::ranges::find_if(out, [&](const Upgrade& u) { return u.stat.label == s.label; });
            if (it == out.end()) out.push_back({s, e.name});
            else if (s.best > it->stat.best) *it = {s, e.name};
        }
    }
    std::ranges::sort(out, [](const Upgrade& a, const Upgrade& b) { return a.stat.label < b.stat.label; });
    return out;
}

inline const char* RarityName(int r)
{
    switch (r) {
        case kBlue: return "Blue";
        case kPurple: return "Purple";
        case kGold: return "Gold";
        case kGreen: return "Green";
        default: return "White";
    }
}

}  // namespace gwr::item_collector
