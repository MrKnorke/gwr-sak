#pragma once
// Enemy list: which "kind" of foe a name belongs to, and the one-mark-per-radar-radius rule for the
// pre-Searing enemy spawns on the world map. No game access, so the tests can use it.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace gwr::enemy_list {

// A spawn mark covers this much ground: the compass (radar) radius in game units.
inline constexpr float kRadarRadius = 5000.0f;

// The kind a foe is marked as: its creature type from the wiki table ("Charr" for Charr Prowler, Charr
// Shaman, ...), so all variants share one mark. Humans share a type but are not one kind of foe, and
// a foe the table does not know stays itself.
[[nodiscard]] inline std::string FamilyOf(std::string_view name, std::string_view type)
{
    if (type.empty() || type == "Human" || type == "NPC") return std::string(name);
    return std::string(type);
}

[[nodiscard]] inline bool Within(float ax, float ay, float bx, float by, float radius)
{
    return std::hypot(ax - bx, ay - by) < radius;
}

// Is there a spawn mark of this kind in this area closer than `radius` to (x, y)?
template <class Spawn>
[[nodiscard]] bool HasMarkNear(const std::vector<Spawn>& marks, uint32_t map_id, std::string_view family, float x, float y,
                               float radius = kRadarRadius)
{
    return std::ranges::any_of(marks, [&](const Spawn& m) {
        return m.map_id == map_id && m.name == family && Within(m.x, m.y, x, y, radius);
    });
}

// Marks of older versions were one per foe name: rename each to its kind (`family_of(name)`) and drop
// the ones that now lie within `radius` of an earlier mark of the same kind. Returns how many were dropped.
template <class Spawn, class FamilyFn>
size_t Collapse(std::vector<Spawn>& marks, FamilyFn&& family_of, float radius = kRadarRadius)
{
    std::vector<Spawn> kept;
    kept.reserve(marks.size());
    for (auto& m : marks) {
        m.name = family_of(m.name);
        if (!HasMarkNear(kept, m.map_id, m.name, m.x, m.y, radius)) kept.push_back(std::move(m));
    }
    const size_t dropped = marks.size() - kept.size();
    marks = std::move(kept);
    return dropped;
}

}  // namespace gwr::enemy_list
