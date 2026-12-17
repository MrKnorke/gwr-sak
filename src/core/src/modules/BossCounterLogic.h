// Boss counter: how often a character has killed each boss (named foe with a boss glow), per map.
// Game-independent (tested in tests/BossCounterTests.cpp); the module watches the agents in explorable areas.
#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace gwr::boss_counter {

// One boss in one map. The English name is the key (stable across game languages); `local` is the
// name in the game's language at the last kill, shown in the window.
struct Kill {
    std::string name;
    std::string local;
    uint32_t map = 0;
    uint32_t profession = 0;  // primary profession 0-10 (None, W, R, Mo, N, Me, E, A, Rt, P, D)
    int kills = 0;
    int hard_mode = 0;  // how many of the kills were in Hard Mode
    int64_t first = 0;  // unix time of the first and the last kill
    int64_t last = 0;
};

inline Kill* Find(std::vector<Kill>& kills, std::string_view name, uint32_t map)
{
    const auto it = std::ranges::find_if(kills, [&](const Kill& k) { return k.map == map && k.name == name; });
    return it != kills.end() ? &*it : nullptr;
}

// Counts one kill of `name` in `map`; returns the entry.
inline Kill& Record(std::vector<Kill>& kills, std::string_view name, std::string_view local, uint32_t map, uint32_t profession,
                    bool hard_mode, int64_t now)
{
    Kill* k = Find(kills, name, map);
    if (!k) {
        kills.push_back({});
        k = &kills.back();
        k->name = std::string(name);
        k->map = map;
        k->first = now;
    }
    if (!local.empty()) k->local = std::string(local);
    if (profession) k->profession = profession;
    ++k->kills;
    if (hard_mode) ++k->hard_mode;
    k->last = now;
    return *k;
}

// All kills of one boss, over every map.
inline int TotalOf(const std::vector<Kill>& kills, std::string_view name)
{
    int n = 0;
    for (const auto& k : kills) {
        if (k.name == name) n += k.kills;
    }
    return n;
}

inline std::string Lower(std::string_view s)
{
    std::string out(s);
    std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

// Search over the English and the localized name, case-insensitive; `needle` already lowercased.
inline bool Matches(const Kill& k, std::string_view needle)
{
    if (needle.empty()) return true;
    return Lower(k.name).find(needle) != std::string::npos || Lower(k.local).find(needle) != std::string::npos;
}

// Name shown in the window: the localized one when known.
inline const std::string& Display(const Kill& k)
{
    return k.local.empty() ? k.name : k.local;
}

// A counter shown on the game screen: one boss in one map, or in all maps (map 0).
struct Pin {
    std::string name;
    uint32_t map = 0;
};

inline bool SamePin(const Pin& p, std::string_view name, uint32_t map)
{
    return p.name == name && p.map == map;
}

// Kills of a boss in one map, or in every map when `map` is 0.
inline int Count(const std::vector<Kill>& kills, std::string_view name, uint32_t map)
{
    if (map == 0) return TotalOf(kills, name);
    int n = 0;
    for (const auto& k : kills) {
        if (k.name == name && k.map == map) n += k.kills;
    }
    return n;
}

// Sets the counter of a boss in one map (or in every map, map 0) back to zero; the entries stay so
// the boss is still listed. Returns whether anything changed.
inline bool Reset(std::vector<Kill>& kills, std::string_view name, uint32_t map)
{
    bool changed = false;
    for (auto& k : kills) {
        if (k.name != name || (map != 0 && k.map != map)) continue;
        changed |= k.kills != 0 || k.hard_mode != 0;
        k.kills = 0;
        k.hard_mode = 0;
    }
    return changed;
}

// The map of the latest kill of a boss (0 if never killed).
inline uint32_t LastMap(const std::vector<Kill>& kills, std::string_view name)
{
    uint32_t map = 0;
    int64_t last = -1;
    for (const auto& k : kills) {
        if (k.name == name && k.last > last) {
            last = k.last;
            map = k.map;
        }
    }
    return map;
}

// One line per boss over all maps (for the ungrouped list): kills summed, last kill the latest.
struct Total {
    std::string name;
    std::string local;
    uint32_t profession = 0;
    int kills = 0;
    int hard_mode = 0;
    int64_t last = 0;
    uint32_t last_map = 0;  // where the latest kill was
    std::vector<uint32_t> maps;
};

inline std::vector<Total> Totals(const std::vector<const Kill*>& kills)
{
    std::vector<Total> out;
    for (const Kill* k : kills) {
        auto it = std::ranges::find_if(out, [&](const Total& t) { return t.name == k->name; });
        if (it == out.end()) {
            out.push_back({});
            it = out.end() - 1;
            it->name = k->name;
        }
        if (k->last >= it->last) {
            it->last = k->last;
            it->last_map = k->map;
            if (!k->local.empty()) it->local = k->local;
        }
        if (k->profession) it->profession = k->profession;
        it->kills += k->kills;
        it->hard_mode += k->hard_mode;
        if (std::ranges::find(it->maps, k->map) == it->maps.end()) it->maps.push_back(k->map);
    }
    return out;
}

}  // namespace gwr::boss_counter
