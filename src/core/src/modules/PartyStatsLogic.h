#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Skill usage per party member (port of GWToolbox++ PartyStatisticsWindow, MIT). Game independent so it can be
// unit tested: the module feeds it the party and the skill packets.
namespace gwr::party_stats {

// Removes " [henchman type]" and " (2)" style suffixes, so a member keeps the same key across maps.
std::wstring SanitizeName(std::wstring_view name);

struct SkillCount {
    uint32_t skill_id = 0;
    uint32_t count = 0;
};

struct Member {
    std::wstring key;  // sanitized encoded name
    uint32_t agent_id = 0;
    uint32_t party_idx = 0;
    uint32_t total = 0;  // skills used, all skills together
    std::vector<SkillCount> skills;  // skill bar first (when known), then other skills in order of first use

    [[nodiscard]] float Percent(const SkillCount& s) const { return total ? 100.0f * static_cast<float>(s.count) / static_cast<float>(total) : 0.0f; }
};

// One party window entry, as seen right now.
struct Slot {
    std::wstring key;
    uint32_t agent_id = 0;
    std::vector<uint32_t> bar_skills;  // own character and heroes; empty when unknown (other players, henchmen)
};

class Stats {
public:
    // Takes the current party. Members with a known key keep their counts (also with a new agent id after a map
    // change), new ones start at zero, members no longer in the party are dropped. Party order follows `slots`.
    void SetMembers(const std::vector<Slot>& slots);
    // A skill use by an agent; false when the agent is not a party member or the skill is "no skill".
    bool Record(uint32_t agent_id, uint32_t skill_id);
    void Clear() { members_.clear(); }

    [[nodiscard]] const std::vector<Member>& Members() const { return members_; }
    [[nodiscard]] const Member* ByIndex(size_t party_idx) const;
    [[nodiscard]] const Member* ByAgent(uint32_t agent_id) const;

private:
    std::vector<Member> members_;
};

// "<who> used <skill> 3 times." as GWToolbox posts it.
std::string SkillLine(std::string_view who, std::string_view skill, uint32_t count);

// /skillstats [reset | <member> [<skill>]], numbers start at 1.
struct Command {
    enum class Kind { Self, Reset, Member, MemberSkill, Error };
    Kind kind = Kind::Self;
    size_t member = 0;  // 0-based
    size_t skill = 0;   // 0-based
    std::string error;
};
Command ParseCommand(const std::vector<std::wstring>& args, size_t member_count);

}
