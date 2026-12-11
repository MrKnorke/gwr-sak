#include "PartyStatsLogic.h"

#include <algorithm>
#include <cwctype>
#include <format>
#include <optional>

namespace gwr::party_stats {

std::wstring SanitizeName(std::wstring_view name)
{
    std::wstring out;
    wchar_t skip_until = 0;
    for (const wchar_t c : name) {
        if (skip_until) {
            if (c == skip_until) skip_until = 0;
            continue;
        }
        if (c == L'[' || c == L'(') {
            skip_until = c == L'[' ? L']' : L')';
            while (!out.empty() && out.back() == L' ') out.pop_back();
            continue;
        }
        out += c;
    }
    return out;
}

void Stats::SetMembers(const std::vector<Slot>& slots)
{
    std::vector<Member> next;
    next.reserve(slots.size());
    for (const auto& slot : slots) {
        // The same name twice (should not happen): keep the first, like GWToolbox.
        if (std::ranges::any_of(next, [&](const Member& m) { return m.key == slot.key; })) continue;
        Member m;
        if (const auto it = std::ranges::find(members_, slot.key, &Member::key); it != members_.end()) m = std::move(*it);
        else m.key = slot.key;
        m.agent_id = slot.agent_id;
        m.party_idx = static_cast<uint32_t>(next.size());
        for (const auto skill : slot.bar_skills) {
            if (skill && std::ranges::find(m.skills, skill, &SkillCount::skill_id) == m.skills.end()) m.skills.push_back({skill, 0});
        }
        next.push_back(std::move(m));
    }
    members_ = std::move(next);
}

bool Stats::Record(uint32_t agent_id, uint32_t skill_id)
{
    if (!skill_id || !agent_id) return false;
    const auto it = std::ranges::find(members_, agent_id, &Member::agent_id);
    if (it == members_.end()) return false;
    auto skill = std::ranges::find(it->skills, skill_id, &SkillCount::skill_id);
    if (skill == it->skills.end()) {
        it->skills.push_back({skill_id, 0});
        skill = std::prev(it->skills.end());
    }
    ++skill->count;
    ++it->total;
    return true;
}

const Member* Stats::ByIndex(size_t party_idx) const
{
    return party_idx < members_.size() ? &members_[party_idx] : nullptr;
}

const Member* Stats::ByAgent(uint32_t agent_id) const
{
    const auto it = std::ranges::find(members_, agent_id, &Member::agent_id);
    return it == members_.end() ? nullptr : &*it;
}

std::string SkillLine(std::string_view who, std::string_view skill, uint32_t count)
{
    return std::format("{} used {} {} time{}.", who, skill, count, count == 1 ? "" : "s");
}

namespace {

std::optional<size_t> ParseIndex(const std::wstring& s)
{
    if (s.empty() || s.size() > 4 || !std::ranges::all_of(s, [](wchar_t c) { return std::iswdigit(c) != 0; })) return std::nullopt;
    const auto v = static_cast<size_t>(std::stoul(s));
    if (v == 0) return std::nullopt;
    return v - 1;
}

std::string Narrow(const std::wstring& s)
{
    std::string out;
    for (const wchar_t c : s) out += c < 0x80 ? static_cast<char>(c) : '?';
    return out;
}

}

Command ParseCommand(const std::vector<std::wstring>& args, size_t member_count)
{
    Command c;
    if (args.empty()) return c;
    std::wstring first = args[0];
    std::ranges::transform(first, first.begin(), [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    if (args.size() == 1 && first == L"reset") {
        c.kind = Command::Kind::Reset;
        return c;
    }
    const auto member = ParseIndex(args[0]);
    if (!member || *member >= member_count) {
        c.kind = Command::Kind::Error;
        c.error = member_count ? std::format("Invalid party member '{}', use a number from 1 to {}", Narrow(args[0]), member_count)
                               : std::string("No party statistics yet");
        return c;
    }
    c.member = *member;
    if (args.size() == 1) {
        c.kind = Command::Kind::Member;
        return c;
    }
    const auto skill = ParseIndex(args[1]);
    if (!skill) {
        c.kind = Command::Kind::Error;
        c.error = std::format("Invalid skill number '{}', use a number from 1 upwards", Narrow(args[1]));
        return c;
    }
    c.kind = Command::Kind::MemberSkill;
    c.skill = *skill;
    return c;
}

}
