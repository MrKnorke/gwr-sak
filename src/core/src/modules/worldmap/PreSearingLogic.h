// Pre-Searing quest givers on the World Map: which quests each giver offers and what state each is in
// for the current character. Game-independent (tested in tests/PreSearingTests.cpp).
#pragma once

#include "PreSearingData.h"

#include <algorithm>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace gwr::pre_searing {

enum class State {
    Available,  // can be taken now
    InLog,      // taken, not finished
    Locked,     // an earlier quest of its chain is missing
    Done,
};

// One NPC (English name + area) and the quests he or she gives.
struct Giver {
    std::string name;
    GW::Constants::MapID map;
    std::vector<const pre_searing_data::Quest*> quests;
};

inline const std::vector<Giver>& Givers()
{
    static const std::vector<Giver> givers = [] {
        std::vector<Giver> out;
        for (const auto& q : pre_searing_data::kQuests) {
            auto it = std::ranges::find_if(out, [&](const Giver& g) { return g.map == q.map && g.name == q.giver; });
            if (it == out.end()) {
                out.push_back({q.giver, q.map, {}});
                it = out.end() - 1;
            }
            it->quests.push_back(&q);
        }
        return out;
    }();
    return givers;
}

inline const pre_searing_data::Quest* FindQuest(std::string_view name)
{
    for (const auto& q : pre_searing_data::kQuests) {
        if (name == q.name) return &q;
    }
    return nullptr;
}

inline std::vector<std::string> Requirements(const pre_searing_data::Quest& q)
{
    std::vector<std::string> out;
    std::string_view s = q.requires_one_of;
    while (!s.empty()) {
        const auto bar = s.find('|');
        const std::string_view one = s.substr(0, bar);
        if (one == "@Test") {
            for (const char* t : {"Warrior Test", "Ranger Test", "Monk Test", "Necromancer Test", "Mesmer Test", "Elementalist Test"}) out.emplace_back(t);
        }
        else if (!one.empty()) {
            out.emplace_back(one);
        }
        if (bar == std::string_view::npos) break;
        s.remove_prefix(bar + 1);
    }
    return out;
}

// What is certainly done: what was recorded, plus everything an unfinished or finished later quest of a
// chain needs first (a quest in the log means its predecessor is done; "any test" requirements imply nothing).
inline std::set<std::string> ImpliedDone(const std::set<std::string>& done, const std::set<std::string>& in_log)
{
    std::set<std::string> out = done;
    std::vector<std::string> todo(done.begin(), done.end());
    todo.insert(todo.end(), in_log.begin(), in_log.end());
    while (!todo.empty()) {
        const std::string name = std::move(todo.back());
        todo.pop_back();
        const auto* q = FindQuest(name);
        if (!q || std::string_view(q->requires_one_of) == "@Test") continue;
        const auto req = Requirements(*q);
        if (req.size() != 1) continue;
        if (out.insert(req.front()).second) todo.push_back(req.front());
    }
    return out;
}

inline State StateOf(const pre_searing_data::Quest& q, const std::set<std::string>& done, const std::set<std::string>& in_log)
{
    if (done.contains(q.name)) return State::Done;
    if (in_log.contains(q.name)) return State::InLog;
    const auto req = Requirements(q);
    if (req.empty()) return State::Available;
    const bool met = std::ranges::any_of(req, [&](const std::string& r) { return done.contains(r); });
    return met ? State::Available : State::Locked;
}

// The state that stands for a whole giver (the figure's colour): something to take beats a quest under way
// beats a locked one beats all done.
inline State Overall(const Giver& g, const std::set<std::string>& done, const std::set<std::string>& in_log)
{
    bool inlog = false, locked = false;
    for (const auto* q : g.quests) {
        switch (StateOf(*q, done, in_log)) {
            case State::Available: return State::Available;
            case State::InLog: inlog = true; break;
            case State::Locked: locked = true; break;
            case State::Done: break;
        }
    }
    return inlog ? State::InLog : locked ? State::Locked : State::Done;
}

}  // namespace gwr::pre_searing
